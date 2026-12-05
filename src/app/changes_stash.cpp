// "Stashed changes" (Desktop's one stash per branch, ours = GIT_STASH_MARKER + branch): the entry at the bottom of
// the Changes list, its content view (files + read-only diffs, Restore / Discard), and "Stash all changes".
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/diff_view.h"
#include "app/file_list.h"
#include "app/image_view.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/widgets.h"
#include "imgui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool s_active;                   // the content shows our stash
static GitStashFiles s_files;
static char s_files_sha[72];            // stash the files belong to ("" = none)
static u32 s_files_seq;
static bool s_files_loading;
static FileListState s_flist = { -1, false, false, -1, -1 };
static DiffFile* s_diff;
static i32 s_diff_index = -1;
static u32 s_diff_seq;
static bool s_diff_loading;
static DiffViewState s_dv;
static bool s_confirm_drop, s_confirm_overwrite;
static UiRepoBind s_confirm_repo;       // the repository the confirmation is of
static u32 s_task;                      // stash write task in flight

static const GitStashEntry* our_stash(const RepoSnap* s) {
    return s && s->our_stash >= 0 && (u32)s->our_stash < s->stashes.entries.count ? &s->stashes.entries.data[s->our_stash] : nullptr;
}

static void free_diff() {
    if (s_diff) {
        diff_file_free(s_diff);
        free(s_diff);
        s_diff = nullptr;
    }
    s_diff_index = -1;
    diff_view_reset(&s_dv);
}

bool stash_view_active() { return s_active && our_stash(repo_snap()); }

void stash_view_set(bool on) {
    s_active = on;
    if (on) changes_file_picked_clear();
}

// ---- loading ----------------------------------------------------------------------------------------------------

namespace {
struct StashFilesReq {
    u32 seq;
    char repo[1024];
    u32 index;
    char sha[72];
    GitStashFiles files;
};
struct StashDiffReq {
    u32 seq;
    i32 index;
    char repo[1024];
    GitStashFiles* files;       // the view's (only read; the view keeps it while the task runs: s_files_loading)
    DiffFile diff;
};
}  // namespace

static void files_work(TaskCtx* t) {
    StashFilesReq* r = (StashFilesReq*)t->user;
    t->ok = git_stash_files(r->repo, r->index, &r->files, &t->err);
}

static void files_done(TaskCtx* t) {
    StashFilesReq* r = (StashFilesReq*)t->user;
    if (r->seq == s_files_seq) {
        s_files_loading = false;
        if (t->ok) {
            git_stash_files_free(&s_files);
            s_files = r->files;
            r->files = {};
            snprintf(s_files_sha, sizeof(s_files_sha), "%s", r->sha);
            s_flist = { s_files.files.count ? 0 : -1, false, false, -1, 0 };
            free_diff();
        } else {
            changes_task_error("Could not read the stash", t, "git stash show");
        }
    }
    git_stash_files_free(&r->files);
    free(r);
}

static void diff_work(TaskCtx* t) {
    StashDiffReq* r = (StashDiffReq*)t->user;
    DiffOpts o = {};
    o.context = -1;
    o.ignore_whitespace = g_settings.diff_hide_whitespace;
    o.max_bytes = 5 * MiB;
    o.max_lines = 200000;
    t->ok = chg_stash_file_diff(r->repo, r->files, (u32)r->index, &o, &r->diff, &t->err);
}

static void diff_done(TaskCtx* t) {
    StashDiffReq* r = (StashDiffReq*)t->user;
    if (r->seq == s_diff_seq) {
        s_diff_loading = false;
        free_diff();
        if (t->ok) {
            s_diff = (DiffFile*)calloc(1, sizeof(DiffFile));
            if (s_diff) {
                *s_diff = r->diff;
                r->diff = {};
                s_diff_index = r->index;
            }
        }
    }
    diff_file_free(&r->diff);
    free(r);
}

static void ensure_loaded(const RepoSnap* s) {
    const GitStashEntry* e = our_stash(s);
    if (!e || !repo_path()) return;
    const char* sha = git_stash_str(&s->stashes, e->sha);
    // A diff task reads s_files: the file list is only replaced while none runs.
    if (strcmp(sha, s_files_sha) != 0 && !s_files_loading && !s_diff_loading) {
        StashFilesReq* r = (StashFilesReq*)calloc(1, sizeof(StashFilesReq));
        if (!r) return;
        r->seq = ++s_files_seq;
        snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
        r->index = e->index;
        snprintf(r->sha, sizeof(r->sha), "%s", sha);
        const TaskDesc d = { "Reading the stash", r->repo, TASK_READ, files_work, files_done, r };
        if (task_start(&d)) s_files_loading = true;
        else free(r);
        return;
    }
    if (strcmp(sha, s_files_sha) != 0) return;
    if (s_files_loading || s_diff_loading || s_flist.selected < 0 || s_flist.selected == s_diff_index) return;
    StashDiffReq* r = (StashDiffReq*)calloc(1, sizeof(StashDiffReq));
    if (!r) return;
    r->seq = ++s_diff_seq;
    r->index = s_flist.selected;
    r->files = &s_files;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    const TaskDesc d = { "Loading diff", r->repo, TASK_READ, diff_work, diff_done, r };
    if (task_start(&d)) s_diff_loading = true;
    else free(r);
}

// ---- actions ------------------------------------------------------------------------------------------------------

namespace {
struct StashTaskReq {
    ChgStashReq req;
};
}  // namespace

static void stash_work(TaskCtx* t) {
    StashTaskReq* r = (StashTaskReq*)t->user;
    GitOpResult res = {};
    t->ok = chg_stash_run(&r->req, &res, &t->err);
    if (t->ok && res.outcome == GO_NOTHING) {
        t->ok = false;
        err_set(&t->err, "There are no local changes to stash.");
    } else if (!t->ok && res.fail == GF_LOCAL_CHANGES && r->req.op == CHG_STASH_POP) {
        Err e = t->err;
        err_set(&t->err, "Your local changes would be overwritten by the stashed changes. Commit, stash or discard them first.\n\n%s", e.msg);
    }
}

static void stash_done(TaskCtx* t) {
    StashTaskReq* r = (StashTaskReq*)t->user;
    s_task = 0;
    static const char* const titles[] = { "Stashing the changes failed", "Restoring the stash failed", "Discarding the stash failed" };
    if (t->ok) {
        if (r->req.op != CHG_STASH_PUSH) s_active = false;
    } else {
        changes_task_error(titles[r->req.op < 3 ? r->req.op : 0], t, r->req.op == CHG_STASH_PUSH ? "git stash push" : nullptr);
    }
    free(r);
}

static void start(u8 op) {
    const RepoSnap* s = repo_snap();
    const GitStashEntry* e = our_stash(s);
    if (!s || !repo_path() || s_task) return;
    StashTaskReq* r = (StashTaskReq*)calloc(1, sizeof(StashTaskReq));
    if (!r) return;
    ChgStashReq& q = r->req;
    snprintf(q.repo, sizeof(q.repo), "%s", repo_path());
    q.op = op;
    snprintf(q.branch, sizeof(q.branch), "%s", repo_branch_name(s));
    q.index = e ? (i32)e->index : -1;
    if (e) snprintf(q.sha, sizeof(q.sha), "%s", git_stash_str(&s->stashes, e->sha));
    static const char* const labels[] = { "Stashing changes", "Restoring stashed changes", "Discarding stashed changes" };
    const TaskDesc d = { labels[op], repo_path(), TASK_WRITE, stash_work, stash_done, r };
    s_task = task_start(&d);
    if (!s_task) free(r);
}

void stash_restore() { start(CHG_STASH_POP); }
void stash_discard_ask() {
    if (!our_stash(repo_snap())) return;
    ui_repo_bind(&s_confirm_repo);
    s_confirm_drop = true;
}

void stash_all() {
    const RepoSnap* s = repo_snap();
    if (!s || s_task) return;
    if (!repo_branch_name(s)[0]) {
        ui_error_show("Can't stash here", "Changes can only be stashed on a branch (HEAD is detached).", nullptr);
        return;
    }
    if (!s->status.entries.count) return;
    if (s->status.conflicted) {
        ui_error_show("Can't stash now", "Resolve the conflicts first: files with conflicts can't be stashed.", nullptr);
        return;
    }
    if (our_stash(s)) {
        ui_repo_bind(&s_confirm_repo);
        s_confirm_overwrite = true;
    } else {
        start(CHG_STASH_PUSH);
    }
}

// ---- drawing ------------------------------------------------------------------------------------------------------

f32 stash_entry_height() { return our_stash(repo_snap()) ? file_list_row_height() + 1.0f : 0.0f; }

void stash_entry(f32 width) {
    const RepoSnap* s = repo_snap();
    const GitStashEntry* e = our_stash(s);
    if (!e) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 h = file_list_row_height(), pad = theme_section_pad();
    dl->AddRectFilled(a, ImVec2(a.x + width, a.y + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + 1.0f));
    if (ImGui::InvisibleButton("##stash_entry", ImVec2(width, h))) stash_view_set(!s_active);
    const bool hov = ImGui::IsItemHovered(), on = stash_view_active();
    const ImVec2 r0(a.x, a.y + 1.0f), r1(a.x + width, a.y + 1.0f + h);
    if (on) dl->AddRectFilled(r0, r1, ui_col(g_pal.secondary_container));
    else if (hov) dl->AddRectFilled(r0, r1, ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.05f)));
    const f32 is = theme_icon_size();
    ui_icon(dl, ICON_FOLDER, ImVec2(floorf(a.x + pad + is * 0.5f), floorf(r0.y + h * 0.5f)), is, ui_col(g_pal.primary));
    ImGui::PushFont(g_fonts.medium, 0.0f);
    dl->AddText(ImVec2(a.x + pad + is + ui_px(6), floorf(r0.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(g_pal.on_surface), "Stashed changes");
    ImGui::PopFont();
    ui_icon(dl, ICON_CHEVRON_RIGHT, ImVec2(floorf(r1.x - pad - ui_px(5)), floorf(r0.y + h * 0.5f)), ui_px(10), ui_col(g_pal.on_surface_variant));
    if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        char ago[64];
        theme_tooltip("Stashed %s (Ctrl+H)", ui_time_ago(e->time, ago, sizeof(ago)));
    }
}

static void file_get(void*, u32 i, FileListItem* out) {
    const GitStashFile& f = s_files.files.data[i];
    out->path = git_stash_files_str(&s_files, f.path);
    const char* old = git_stash_files_str(&s_files, f.old_path);
    out->old_path = f.status == 'R' || f.status == 'C' ? old : nullptr;
    switch (f.status) {
        case 'A': out->badge = f.untracked ? BADGE_UNTRACKED : BADGE_ADDED; break;
        case 'D': out->badge = BADGE_DELETED; break;
        case 'R': out->badge = BADGE_RENAMED; break;
        case 'C': out->badge = BADGE_COPIED; break;
        case 'T': out->badge = BADGE_TYPECHANGE; break;
        default: out->badge = BADGE_MODIFIED; break;
    }
    out->check = CHECK_ON;
}

void stash_content() {
    const RepoSnap* s = repo_snap();
    const GitStashEntry* e = our_stash(s);
    if (!e) return;
    ensure_loaded(s);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    // One header strip: "Stashed changes · N changed files, stashed <when>", Discard / Restore at the right.
    const f32 w = ImGui::GetContentRegionAvail().x, h = theme_header_height(), pad = theme_section_pad();
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.025f));
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(ImGuiCol_Border));
    const f32 ty = floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const char* title = "Stashed changes";
    dl->AddText(ImVec2(a.x + pad, ty), ui_col(g_pal.on_surface), title);
    const f32 title_w = ImGui::CalcTextSize(title).x;
    ImGui::PopFont();
    char ago[64], info[160];
    const bool current = !strcmp(s_files_sha, git_stash_str(&s->stashes, e->sha));
    if (current) snprintf(info, sizeof(info), "\xC2\xB7  %u changed file%s, stashed %s", s_files.files.count, s_files.files.count == 1 ? "" : "s",
                          ui_time_ago(e->time, ago, sizeof(ago)));
    else snprintf(info, sizeof(info), "\xC2\xB7  Loading...");

    // Buttons at the right: Discard (outlined), Restore (primary).
    const f32 fh = ImGui::GetFrameHeight(), by = floorf(a.y + (h - fh) * 0.5f);
    const f32 rw = chg_button_w("Restore"), dw = chg_button_w("Discard");
    const f32 info_x = a.x + pad + title_w + ui_px(6);
    ui_text_ellipsis(dl, ImVec2(info_x, ty), a.x + w - pad - rw - dw - ui_px(16) - info_x, info, ui_col(g_pal.on_surface_variant));
    const bool busy = s_task != 0;     // Restore starts a task: End must match Begin
    if (busy) ImGui::BeginDisabled();
    ImGui::SetCursorScreenPos(ImVec2(a.x + w - pad - rw - ui_px(6) - dw, by));
    if (theme_button("Discard")) stash_discard_ask();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) theme_tooltip("Delete the stashed changes (git stash drop)");
    ImGui::SetCursorScreenPos(ImVec2(a.x + w - pad - rw, by));
    if (theme_button_primary("Restore")) stash_restore();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) theme_tooltip("Move the changes back into the working directory (git stash pop)");
    if (busy) ImGui::EndDisabled();
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));

    // Files | diff.
    const ImVec2 b = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const f32 lw = floorf(fminf(ui_px(240), avail.x * 0.35f));
    if (!current) {
        ImGui::Dummy(ImVec2(0.0f, 0.0f));       // an item at the moved cursor (ImGui boundary rule)
        return;
    }
    const FileListDesc d = { s_files.files.count, file_get, nullptr, nullptr, false, false, 0, "The stash is empty" };
    ImGui::SetCursorScreenPos(b);
    ImGui::BeginChild("##stash_files", ImVec2(lw, avail.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    const FileListResult r = file_list_draw("##stash_list", &d, &s_flist, ImVec2(lw, avail.y));
    ImGui::EndChild();
    if (r.selection_changed) ensure_loaded(s);
    dl->AddRectFilled(ImVec2(b.x + lw, b.y), ImVec2(b.x + lw + 1.0f, b.y + avail.y), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::SetCursorScreenPos(ImVec2(b.x + lw + 1.0f, b.y));
    ImGui::BeginChild("##stash_diff", ImVec2(fmaxf(avail.x - lw - 1.0f, 1.0f), avail.y), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (s_flist.selected >= 0 && (u32)s_flist.selected < s_files.files.count) {
        FileListItem it = {};
        file_get(nullptr, (u32)s_flist.selected, &it);
        const bool shown = s_diff && s_diff_index == s_flist.selected;
        if (diff_view_header(it.path, it.old_path, it.badge, shown ? s_diff->added : 0, shown ? s_diff->removed : 0) & DVH_WHITESPACE) {
            free_diff();
            ensure_loaded(s);
        }
        if (shown) {
            DiffViewOpts o = {};
            o.file = s_diff;
            o.split = g_settings.diff_split;
            // Images: the stash's base vs the stash (untracked files: only the untracked-files commit).
            const GitStashFile& sf = s_files.files.data[s_flist.selected];
            char old_rev[96];
            snprintf(old_rev, sizeof(old_rev), "%s^1", s_files.sha);
            const ImageDiffSrc img = { repo_path(), sf.untracked ? nullptr : old_rev, it.old_path, sf.untracked ? s_files.untracked_sha : s_files.sha,
                                       it.path, 0 };
            o.image = &img;
            diff_view_draw("##stash_dv", &o, &s_dv, ImGui::GetContentRegionAvail());
        } else {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + ui_px(8), p.y + ui_px(8)), ui_col(g_pal.on_surface_variant), "Loading the diff...");
        }
    }
    ImGui::EndChild();
}

void stash_dialogs_draw() {
    ui_repo_keep(&s_confirm_repo, &s_confirm_drop);
    ui_repo_keep(&s_confirm_repo, &s_confirm_overwrite);
    if (ui_modal_begin("##stash_drop", "Discard the stash?", &s_confirm_drop, ui_px(400))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted("Are you sure you want to discard the stashed changes on this branch? They can't be recovered here.");
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel", "Discard" };
        if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) start(CHG_STASH_DROP);
        ui_modal_end();
    }
    if (ui_modal_begin("##stash_over", "Overwrite the stash?", &s_confirm_overwrite, ui_px(420))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted("There are already stashed changes on this branch. Stashing again discards them and stashes "
                               "your current changes instead.");
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel", "Overwrite" };
        if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) start(CHG_STASH_PUSH);
        ui_modal_end();
    }
}
