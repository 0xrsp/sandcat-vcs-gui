// The commit detail pane of the History / compare views and the stash view: commit header (subject, body, author /
// committer, sha, parents, totals), the changed files and the selected file's diff, all loaded on read tasks.
#include "app/app.h"
#include "app/commit_list.h"
#include "app/history.h"
#include "app/image_view.h"
#include "app/repo.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/views.h"
#include "app/widgets.h"
#include "core/file.h"
#include "imgui_internal.h"
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static f32 s_files_width = 240.0f;      // file list width, 100 % pixels (shared by every detail pane)

// ---- loading ------------------------------------------------------------------------------------------------------

namespace {
struct HistDetailReq {
    HistDetailView* view;       // static storage of a view (outlives every task)
    u32 token;
    char repo[1024];
    char sha[72];
    bool stash;
    u32 stash_index;
};
struct HistDiffReq {
    HistDetailView* view;
    u32 token;
    char repo[1024];
    u32 file;
    HistFileRef ref;
    DiffOpts opts;
};
}  // namespace

static void detail_free_ptr(HistDetail* d) {
    if (!d) return;
    hist_detail_free(d);
    free(d);
}

static void diff_free_ptr(DiffFile* f) {
    if (!f) return;
    diff_file_free(f);
    free(f);
}

static void detail_work(TaskCtx* t) {
    HistDetailReq* r = (HistDetailReq*)t->user;
    HistDetail* d = (HistDetail*)calloc(1, sizeof(HistDetail));
    if (!d) return;
    t->payload = d;
    t->ok = r->stash ? hist_load_stash(r->repo, r->stash_index, r->sha, d, &t->err) : hist_load_commit(r->repo, r->sha, d, &t->err);
}

static void load_diff(HistDetailView* v, u32 file);

static void detail_done(TaskCtx* t) {
    HistDetailReq* r = (HistDetailReq*)t->user;
    HistDetail* d = (HistDetail*)t->payload;
    HistDetailView* v = r->view;
    if (v->token == r->token) {
        v->loading = false;
        if (t->ok && d) {
            v->detail = d;
            d = nullptr;
            v->error[0] = 0;
            v->files.selected = v->detail->d.files.count ? 0 : -1;
            v->files.scroll_to_selected = true;
            if (v->files.selected >= 0) load_diff(v, 0);
        } else if (!task_was_cancelled(t)) {
            snprintf(v->error, sizeof(v->error), "%s", t->err.msg[0] ? t->err.msg : "out of memory");
        }
    }
    detail_free_ptr(d);
    free(r);
}

static void diff_work(TaskCtx* t) {
    HistDiffReq* r = (HistDiffReq*)t->user;
    DiffFile* f = (DiffFile*)calloc(1, sizeof(DiffFile));
    if (!f) return;
    t->payload = f;
    t->ok = hist_load_file_diff(r->repo, &r->ref, &r->opts, f, &t->err);
}

static void diff_done(TaskCtx* t) {
    HistDiffReq* r = (HistDiffReq*)t->user;
    DiffFile* f = (DiffFile*)t->payload;
    HistDetailView* v = r->view;
    if (v->diff_token == r->token) {
        v->diff_loading = false;
        if (t->ok && f) {
            diff_free_ptr(v->diff);
            v->diff = f;
            f = nullptr;
            v->diff_file = (i32)r->file;
            v->diff_error[0] = 0;
            diff_view_reset(&v->dv);
        } else if (!task_was_cancelled(t)) {
            snprintf(v->diff_error, sizeof(v->diff_error), "%s", t->err.msg[0] ? t->err.msg : "out of memory");
        }
    }
    diff_free_ptr(f);
    free(r);
}

static void load_diff(HistDetailView* v, u32 file) {
    if (!v->detail) return;
    HistDiffReq* r = (HistDiffReq*)calloc(1, sizeof(HistDiffReq));
    if (!r) return;
    if (!hist_file_ref(v->detail, file, &r->ref)) {
        free(r);
        return;
    }
    r->view = v;
    r->token = ++v->diff_token;
    snprintf(r->repo, sizeof(r->repo), "%s", v->repo);
    r->file = file;
    r->opts.ignore_whitespace = g_settings.diff_hide_whitespace;
    r->opts.context = -1;
    r->opts.max_bytes = v->show_anyway ? 0 : 5 * MiB;
    r->opts.max_lines = v->show_anyway ? 0 : 200000;
    v->diff_ws = g_settings.diff_hide_whitespace;
    const TaskDesc d = { "Loading diff", v->repo, TASK_READ, diff_work, diff_done, r };
    if (task_start(&d)) {
        v->diff_loading = true;
        v->diff_file = (i32)file;
        v->diff_error[0] = 0;
    } else {
        free(r);
    }
}

static void drop_detail(HistDetailView* v) {
    detail_free_ptr(v->detail);
    v->detail = nullptr;
    ++v->diff_token;
    v->diff_loading = false;
    diff_free_ptr(v->diff);
    v->diff = nullptr;
    v->diff_file = -1;
    v->diff_error[0] = 0;
    v->show_anyway = false;
    diff_view_reset(&v->dv);
    v->files.selected = -1;
}

static void start_detail(HistDetailView* v, const char* repo, const char* sha, bool stash, u32 index) {
    drop_detail(v);
    snprintf(v->repo, sizeof(v->repo), "%s", repo);
    snprintf(v->want, sizeof(v->want), "%s", sha);
    v->want_stash = stash;
    v->want_stash_index = index;
    v->error[0] = 0;
    HistDetailReq* r = (HistDetailReq*)calloc(1, sizeof(HistDetailReq));
    if (!r) return;
    r->view = v;
    r->token = ++v->token;
    snprintf(r->repo, sizeof(r->repo), "%s", repo);
    snprintf(r->sha, sizeof(r->sha), "%s", sha);
    r->stash = stash;
    r->stash_index = index;
    const TaskDesc d = { stash ? "Loading stash" : "Loading commit", repo, TASK_READ, detail_work, detail_done, r };
    if (task_start(&d)) v->loading = true;
    else free(r);
}

void hist_view_show_commit(HistDetailView* v, const char* repo, const char* sha) {
    if (!repo || !sha || !sha[0]) return hist_view_clear(v);
    if (!v->want_stash && !strcmp(v->want, sha) && !strcmp(v->repo, repo) && (v->detail || v->loading || v->error[0])) return;
    start_detail(v, repo, sha, false, 0);
}

void hist_view_show_stash(HistDetailView* v, const char* repo, u32 index, const char* sha) {
    if (!repo || !sha || !sha[0]) return hist_view_clear(v);
    if (v->want_stash && v->want_stash_index == index && !strcmp(v->want, sha) && !strcmp(v->repo, repo) &&
        (v->detail || v->loading || v->error[0]))
        return;
    start_detail(v, repo, sha, true, index);
}

void hist_view_clear(HistDetailView* v) {
    drop_detail(v);
    ++v->token;
    v->loading = false;
    v->want[0] = 0;
    v->error[0] = 0;
}

void hist_view_select_file(HistDetailView* v, u32 file) {
    if (!v->detail || file >= v->detail->d.files.count) return;
    v->files.selected = (i32)file;
    v->files.scroll_to_selected = true;
    v->show_anyway = false;
    load_diff(v, file);
}

void hist_view_free(HistDetailView* v) {
    hist_view_clear(v);
    diff_view_free(&v->dv);
}
// ---- drawing ------------------------------------------------------------------------------------------------------

static void file_get(void* user, u32 i, FileListItem* out) {
    const HistDetail* d = ((HistDetailView*)user)->detail;
    const GitCommitFile& f = d->d.files.data[i];
    out->path = git_detail_str(&d->d, f.path);
    const char* old = git_detail_str(&d->d, f.old_path);
    out->old_path = f.old_path != f.path && strcmp(old, out->path) ? old : nullptr;
    out->badge = hist_badge_of(f.status);
    if (d->stash && i < d->untracked.count && d->untracked.data[i]) out->badge = BADGE_UNTRACKED;
    out->check = CHECK_OFF;
}

static void full_path(const char* rel, char* out, u32 cap) {
    const GitRepoInfo* info = repo_info();
    const char* top = info ? git_repo_str(info, info->toplevel) : "";
    snprintf(out, cap, "%s%s%s", top, top[0] ? "/" : "", rel);
    for (char* p = out; *p; ++p)
        if (*p == '/') *p = '\\';
}

static void file_menu(void* user, u32 i) {
    const HistDetail* d = ((HistDetailView*)user)->detail;
    if (!d || i >= d->d.files.count) return;
    const char* rel = git_detail_str(&d->d, d->d.files.data[i].path);
    char full[2048];
    full_path(rel, full, sizeof(full));
    if (ImGui::MenuItem("Copy file path")) ImGui::SetClipboardText(full);
    if (ImGui::MenuItem("Copy relative file path")) ImGui::SetClipboardText(rel);
    ImGui::Separator();
    wchar_t wfull[2048];
    const bool exists = wide_from_utf8(wfull, ARRAY_COUNT(wfull), full) && GetFileAttributesW(wfull) != INVALID_FILE_ATTRIBUTES;
    if (ImGui::MenuItem("Show in Explorer")) app_show_in_explorer(exists ? full : repo_path());
    if (ImGui::MenuItem("Open in editor", nullptr, false, exists)) app_open_in_editor(full);
}

// A clickable short sha / link in the meta row. True when clicked.
static bool link(ImDrawList* dl, ImVec2 pos, const char* text, const char* tooltip, ImU32 col) {
    const ImVec2 ts = ImGui::CalcTextSize(text);
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushID(text);
    const bool pressed = ImGui::InvisibleButton("##link", ts);
    const bool hov = ImGui::IsItemHovered();
    ImGui::PopID();
    dl->AddText(pos, col, text);
    if (hov) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddRectFilled(ImVec2(pos.x, floorf(pos.y + ts.y)), ImVec2(pos.x + ts.x, floorf(pos.y + ts.y) + 1.0f), col);
        if (tooltip) ImGui::SetTooltip("%s", tooltip);
    }
    return pressed;
}

static bool s_body_open = true;         // commit message body shown under the header (every detail pane)

// Header, dense: subject (one line, a chevron folds the body), one meta line (author · time · sha · +N −M in K files
// · parents), then the body box (at most a few lines, scrolls) when unfolded.
static void draw_header(HistDetailView* v, f32 w) {
    const HistDetail* d = v->detail;
    const GitLog* log = &d->d.log;
    const GitCommit* c = &log->commits.data[0];
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 pad = theme_section_pad(), inner = w - pad * 2.0f;
    const f32 lh = ImGui::GetTextLineHeight();
    const ImU32 dim = ui_col(g_pal.on_surface_variant), fg = ui_col(g_pal.on_surface);
    dl->ChannelsSplit(2);       // background (0) drawn once the height is known
    dl->ChannelsSetCurrent(1);
    f32 y = a.y + ui_px(5);

    // Subject (copy through its context menu); the chevron folds the body.
    const char* subject = git_log_str(log, c->subject);
    const char* body = git_log_str(log, c->body);
    f32 sx = a.x + pad;
    if (body[0]) {
        const f32 cs = lh;
        ImGui::SetCursorScreenPos(ImVec2(sx - ui_px(3), y));
        if (ImGui::InvisibleButton("##body_fold", ImVec2(cs, lh))) s_body_open = !s_body_open;
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip(s_body_open ? "Hide the message body" : "Show the message body");
        ui_icon(dl, s_body_open ? ICON_CHEVRON_DOWN : ICON_CHEVRON_RIGHT, ImVec2(floorf(sx - ui_px(3) + cs * 0.5f), floorf(y + lh * 0.5f)), ui_px(10),
                hov ? fg : dim);
        sx += cs;
    }
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const char* shown = subject[0] ? subject : "(no message)";
    ImGui::SetCursorScreenPos(ImVec2(sx, y));
    const f32 subj_max = a.x + w - pad - sx;
    ImGui::InvisibleButton("##subject", ImVec2(fmaxf(fminf(ImGui::CalcTextSize(shown).x, subj_max), 1.0f), lh));
    ui_text_ellipsis(dl, ImVec2(sx, y), subj_max, shown, fg);
    ImGui::PopFont();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && ImGui::CalcTextSize(shown).x > subj_max) ImGui::SetTooltip("%s", shown);
    if (ImGui::BeginPopupContextItem("##subject_menu")) {
        if (ImGui::MenuItem("Copy message")) ImGui::SetClipboardText(git_log_str(log, c->message));
        if (ImGui::MenuItem("Copy SHA")) ImGui::SetClipboardText(d->sha);
        ImGui::EndPopup();
    }
    y += lh + ui_px(3);

    // Meta line: author (+ committer), time, sha + copy, totals, parents.
    char buf[600], ago[64], date[32];
    f32 x = a.x + pad;
    auto text = [&](const char* s, ImU32 col) {
        dl->AddText(ImVec2(x, y), col, s);
        x += ImGui::CalcTextSize(s).x;
    };
    auto sep = [&]() { text("  \xC2\xB7  ", dim); };
    const char* author = git_log_str(log, c->author_name);
    const char* committer = git_log_str(log, c->committer_name);
    const bool other = strcmp(author, committer) != 0;     // (the tooltip shows both emails)
    if (d->stash) {
        snprintf(buf, sizeof(buf), "stash@{%u}", d->stash_index);
        text(buf, fg);
        text(" stashed ", dim);
    } else {
        text(author, fg);
        if (other) {
            text(" authored, ", dim);
            text(committer, fg);
        }
        text(" committed ", dim);
    }
    const f32 tx = x;
    text(ui_time_ago(c->committer_time, ago, sizeof(ago)), dim);
    if (ImGui::IsMouseHoveringRect(ImVec2(tx, y), ImVec2(x, y + lh))) {
        char adate[32];
        if (other || c->author_time != c->committer_time)
            ImGui::SetTooltip("Authored %s by %s <%s>\nCommitted %s by %s <%s>", commit_list_date(c->author_time, adate, sizeof(adate)), author,
                              git_log_str(log, c->author_email), commit_list_date(c->committer_time, date, sizeof(date)), committer,
                              git_log_str(log, c->committer_email));
        else
            ImGui::SetTooltip("%s\n%s <%s>", commit_list_date(c->committer_time, date, sizeof(date)), author, git_log_str(log, c->author_email));
    }
    sep();
    // Short sha with a copy button.
    snprintf(buf, sizeof(buf), "%.7s", d->sha);
    ImGui::PushFont(g_fonts.mono, 0.0f);
    if (link(dl, ImVec2(x, y), buf, "Copy the full SHA", fg)) ImGui::SetClipboardText(d->sha);
    x += ImGui::CalcTextSize(buf).x;
    ImGui::PopFont();
    {
        const f32 is = floorf(lh * 0.8f);
        ImGui::SetCursorScreenPos(ImVec2(x + ui_px(3), y));
        if (ImGui::InvisibleButton("##copy_sha", ImVec2(is + ui_px(4), lh))) ImGui::SetClipboardText(d->sha);
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("Copy the full SHA");
        // Two overlapping squares = "copy".
        const ImU32 col = hov ? fg : dim;
        const f32 bx = x + ui_px(5), by = floorf(y + (lh - is) * 0.5f), q = floorf(is * 0.72f);
        dl->AddRect(ImVec2(bx + is - q, by), ImVec2(bx + is, by + q), col, ui_px(2), 1.0f);
        dl->AddRectFilled(ImVec2(bx, by + is - q), ImVec2(bx + q, by + is), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.025f), ui_px(2));
        dl->AddRect(ImVec2(bx, by + is - q), ImVec2(bx + q, by + is), col, ui_px(2), 1.0f);
        x += is + ui_px(7);
    }
    const u32 nfiles = d->d.files.count;
    sep();
    if (!d->stash && (d->added || d->removed)) {
        snprintf(buf, sizeof(buf), "+%u", d->added);
        text(buf, ui_col(g_pal.ok));
        text(" ", dim);
        snprintf(buf, sizeof(buf), "\xE2\x88\x92%u", d->removed);
        text(buf, ui_col(g_pal.error));
        text(" in ", dim);
    }
    snprintf(buf, sizeof(buf), "%u file%s", nfiles, nfiles == 1 ? "" : "s");
    text(buf, dim);

    // Parents (click: select in the list when loaded) on the same line when they fit, else on the next one.
    const f32 right = a.x + w - pad;
    if (!d->stash && c->parent_count) {
        const char* lead = c->parent_count == 1 ? "Parent " : "Parents ";
        ImGui::PushFont(g_fonts.mono, 0.0f);
        const f32 sha_w = ImGui::CalcTextSize("0000000").x;
        ImGui::PopFont();
        const f32 need = ImGui::CalcTextSize("  \xC2\xB7  ").x + ImGui::CalcTextSize(lead).x + (sha_w + ImGui::CalcTextSize("  ").x) * (f32)c->parent_count;
        if (x + need <= right) {
            sep();
        } else {
            y += lh + ui_px(2);
            x = a.x + pad;
        }
        text(lead, dim);
        if (c->parent_count > 1 && ImGui::IsMouseHoveringRect(ImVec2(x - ImGui::CalcTextSize(lead).x, y), ImVec2(x, y + lh)))
            ImGui::SetTooltip("Merge commit: changes are shown against the first parent.");
        ImGui::PushFont(g_fonts.mono, 0.0f);
        for (u32 i = 0; i < c->parent_count; ++i) {
            const char* p = git_commit_parent(log, c, i);
            snprintf(buf, sizeof(buf), "%.7s", p);
            ImGui::PushID((int)i);
            if (link(dl, ImVec2(x, y), buf, i == 0 && c->parent_count > 1 ? "Select this commit (the diff is against it)" : "Select this commit",
                     ui_col(g_pal.primary)) && v->select_commit && !v->select_commit(p))
                history_notice("That parent commit isn't loaded in the list (scroll further down or clear the filter).");
            ImGui::PopID();
            x += ImGui::CalcTextSize(buf).x;
            if (i + 1 < c->parent_count) text("  ", dim);
        }
        ImGui::PopFont();
    } else if (d->stash) {
        const char* note = d->untracked_sha[0] ? "against the base commit, plus its untracked files" : "against the base commit";
        sep();
        ui_text_ellipsis(dl, ImVec2(x, y), right - x, note, dim);
    }
    y += lh;

    // Body: a read-only, selectable box, as tall as its text up to ~5 lines (scrolls beyond).
    if (body[0] && s_body_open) {
        y += ui_px(3);
        const ImGuiStyle& st = ImGui::GetStyle();
        const f32 wrap = inner - st.FramePadding.x * 2.0f - st.ScrollbarSize;
        const f32 text_h = ImGui::CalcTextSize(body, nullptr, false, wrap).y;
        const f32 max_h = fmaxf(lh * 2.0f, fminf(lh * 5.0f, ImGui::GetContentRegionAvail().y * 0.25f));
        const f32 h = floorf(fminf(text_h + ui_px(4), max_h));
        ImGui::SetCursorScreenPos(ImVec2(a.x + pad - st.FramePadding.x, y));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, g_pal.on_surface_variant);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(st.FramePadding.x, ui_px(1)));
        ImGui::InputTextMultiline("##body", (char*)body, strlen(body) + 1, ImVec2(inner + st.FramePadding.x * 2.0f, h),
                                  ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_NoHorizontalScroll);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        y += h;
    }
    y = floorf(y + ui_px(5));
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(a, ImVec2(a.x + w, y), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.025f));
    dl->AddRectFilled(ImVec2(a.x, y - 1.0f), ImVec2(a.x + w, y), ImGui::GetColorU32(ImGuiCol_Border));
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(ImVec2(a.x, y));
    ImGui::Dummy(ImVec2(w, 0.0f));          // an item at the new cursor (ImGui boundary rule), then exactly there
    ImGui::SetCursorScreenPos(ImVec2(a.x, y));
}

static void show_anyway(void* user) {
    HistDetailView* v = (HistDetailView*)user;
    v->show_anyway = true;
    if (v->files.selected >= 0) load_diff(v, (u32)v->files.selected);
}

static void files_and_diff(HistDetailView* v, ImVec2 a, ImVec2 size) {
    const HistDetail* d = v->detail;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 max_w = fmaxf(180.0f, size.x * 0.6f / ui_scale());
    if (s_files_width > max_w) s_files_width = max_w;
    const f32 fw = floorf(s_files_width * ui_scale());

    // Files: "N changed files" strip + list.
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginChild("##files", ImVec2(fw, size.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const f32 h = diff_view_header_height();
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        cdl->AddRectFilled(p, ImVec2(p.x + fw, p.y + h), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.025f));
        cdl->AddRectFilled(ImVec2(p.x, p.y + h - 1.0f), ImVec2(p.x + fw, p.y + h), ImGui::GetColorU32(ImGuiCol_Border));
        char text[64];
        snprintf(text, sizeof(text), "%u changed file%s", d->d.files.count, d->d.files.count == 1 ? "" : "s");
        cdl->AddText(ImVec2(p.x + theme_section_pad(), floorf(p.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(g_pal.on_surface_variant), text);
        ImGui::Dummy(ImVec2(fw, h));
        const FileListDesc fd = { d->d.files.count, file_get, file_menu, v, false, false, CHECK_OFF,
                                  d->stash ? "No changes in this stash" : "No file changes in this commit" };
        const FileListResult r = file_list_draw("##commit_files", &fd, &v->files, ImGui::GetContentRegionAvail());
        if (r.selection_changed && v->files.selected >= 0) {
            v->show_anyway = false;
            load_diff(v, (u32)v->files.selected);
        }
    }
    ImGui::EndChild();
    dl->AddRectFilled(ImVec2(a.x + fw, a.y), ImVec2(a.x + fw + 1.0f, a.y + size.y), ImGui::GetColorU32(ImGuiCol_Border));

    // Diff of the selected file.
    const ImVec2 da(a.x + fw + 1.0f, a.y);
    const ImVec2 ds(fmaxf(size.x - fw - 1.0f, 1.0f), size.y);
    ImGui::SetCursorScreenPos(da);
    ImGui::BeginChild("##diffpane", ds, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const i32 sel = v->files.selected;
    if (sel < 0 || sel >= (i32)d->d.files.count) {
        ui_empty_state(ICON_FILE, d->d.files.count ? "No file selected" : "No changed files", nullptr, nullptr, 0);
    } else {
        FileListItem it = {};
        file_get(v, (u32)sel, &it);
        const bool current = v->diff && v->diff_file == sel && !v->diff_loading;
        const GitCommitFile& cf = d->d.files.data[sel];
        const u8 changed = diff_view_header(it.path, it.old_path, it.badge, current ? v->diff->added : cf.added, current ? v->diff->removed : cf.removed);
        if ((changed & DVH_WHITESPACE) || (v->diff_ws != g_settings.diff_hide_whitespace && !v->diff_loading)) load_diff(v, (u32)sel);
        if (!current) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const char* msg = v->diff_loading ? "Loading the diff\xE2\x80\xA6" : v->diff_error[0] ? v->diff_error : "";
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + ui_px(8), p.y + ui_px(8)),
                                                ui_col(v->diff_error[0] && !v->diff_loading ? g_pal.error : g_pal.on_surface_variant), msg,
                                                nullptr, ds.x - ui_px(16));
        } else {
            DiffViewOpts o = {};
            o.file = v->diff;
            o.split = g_settings.diff_split;
            o.show_anyway = show_anyway;
            o.user = v;
            // Images: the commit (stash) vs its first parent; a stash's untracked files only have the new side.
            HistFileRef ref;
            char old_rev[96] = "";
            ImageDiffSrc img = {};
            if (hist_file_ref(d, (u32)sel, &ref)) {
                if (!ref.untracked) snprintf(old_rev, sizeof(old_rev), "%s^1", ref.sha);
                img = { repo_path(), old_rev[0] ? old_rev : nullptr, ref.old_path, ref.untracked ? ref.untracked_sha : ref.sha, ref.path, 0 };
                o.image = &img;
            }
            diff_view_draw("##hist_diff", &o, &v->dv, ImGui::GetContentRegionAvail());
        }
    }
    ImGui::EndChild();

    // Splitter grab on top of both panes' edges (a child submitted after them, like layout.cpp).
    const f32 grab = ui_px(7);
    ImGui::SetCursorScreenPos(ImVec2(a.x + fw - floorf(grab * 0.5f), a.y));
    ImGui::BeginChild("##files_split", ImVec2(grab, size.y), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorScreenPos(ImVec2(a.x + fw, a.y));
    ui_splitter("##files_splitter", &s_files_width, 180.0f, max_w, size.y);
    ImGui::EndChild();
}

void hist_view_draw(HistDetailView* v) {
    if (!v->detail) {
        if (v->error[0] && !v->loading)
            ui_empty_state(ICON_ERROR, v->want_stash ? "The stash couldn't be loaded" : "The commit couldn't be loaded", v->error, nullptr, 0);
        else if (v->loading)
            ui_empty_state(ICON_COMMIT, "Loading\xE2\x80\xA6", nullptr, nullptr, 0);
        else
            ui_empty_state(ICON_COMMIT, "No commit selected", "Select a commit to see its changes.", nullptr, 0);
        return;
    }
    const ImVec2 a = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(3)));
    ImGui::GetWindowDrawList()->PushClipRect(a, ImVec2(a.x + avail.x, a.y + avail.y), true);
    draw_header(v, avail.x);
    ImGui::GetWindowDrawList()->PopClipRect();
    ImGui::PopStyleVar();
    const f32 y = ImGui::GetCursorScreenPos().y;
    files_and_diff(v, ImVec2(a.x, y), ImVec2(avail.x, fmaxf(a.y + avail.y - y, 1.0f)));
}

// ---- stash view (Changes tab's stash entry, F) ------------------------------------------------------------------------

static HistDetailView s_stash_view = { .diff_file = -1 };

void history_stash_view(u32 index, const char* sha) {
    if (const char* repo = repo_path()) hist_view_show_stash(&s_stash_view, repo, index, sha);
    hist_view_draw(&s_stash_view);
}
