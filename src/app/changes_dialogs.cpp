// Changes dialogs + task plumbing: discard confirmations (files / all / lines; Recycle Bin or, on volumes without
// one, an explicit "delete permanently"), .gitignore, undo last commit, the missing identity prompt (prefilled from
// the signed-in GitHub user), "open with default program".
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/widgets.h"
#include "core/file.h"
#include "gh/user.h"
#include "imgui.h"
#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "shlwapi.lib")

void changes_task_error(const char* title, const TaskCtx* t, const char* command) {
    if (!task_was_cancelled(t)) ui_error_show(title, t->err.msg, command);
}

static bool start_write(const char* label, TaskWorkFn work, TaskDoneFn done, void* user) {
    const TaskDesc d = { label, repo_path(), TASK_WRITE, work, done, user };
    return task_start(&d) != 0;
}

// ---- discard -------------------------------------------------------------------------------------------------

namespace {
struct ChgDiscardDialog {
    bool open;
    bool permanent;             // the volume has no Recycle Bin: files would be deleted for good
    bool recycle_refused;       // ... or the shell refused to recycle these files (discard already ran once)
    bool dont_ask;
    ChgDiscardReq* files;       // one of files / lines
    ChgDiscardLinesReq* lines;
    char title[96];
    char text[1400];
    char list[2048];            // up to a few paths, one per line
};
}  // namespace
static ChgDiscardDialog s_discard;

static void discard_clear();
static void discard_open_or_run();

// Some files can't go to the Recycle Bin: ask in-app whether to delete those for good (the same request runs again
// with `permanent`; what was recycled already is gone and skipped). Takes r.
static void refused_ask(ChgDiscardReq* r) {
    discard_clear();
    s_discard.files = r;
    s_discard.permanent = true;
    s_discard.recycle_refused = true;
    const u32 n = r->not_recycled.count;
    for (u32 k = 0; k < n && k < 8; ++k) {
        const u32 i = r->not_recycled.data[k];
        if (i >= r->files.count) continue;
        const u32 len = (u32)strlen(s_discard.list);
        snprintf(s_discard.list + len, sizeof(s_discard.list) - len, "%s%s", len ? "\n" : "", git_text_get(&r->text, r->files.data[i].path));
    }
    if (n > 8) {
        const u32 len = (u32)strlen(s_discard.list);
        snprintf(s_discard.list + len, sizeof(s_discard.list) - len, "\n... and %u more", n - 8);
    }
    snprintf(s_discard.title, sizeof(s_discard.title), "Delete permanently?");
    snprintf(s_discard.text, sizeof(s_discard.text),
             "%s can't be moved to the Recycle Bin (too large for it, or the drive has none). Delete %s permanently?",
             n == 1 ? "This file" : "These files", n == 1 ? "it" : "them");
    discard_open_or_run();
}

static void discard_files_work(TaskCtx* t) { t->ok = chg_discard_run((ChgDiscardReq*)t->user, &t->err); }
static void discard_files_done(TaskCtx* t) {
    ChgDiscardReq* r = (ChgDiscardReq*)t->user;
    if (!t->ok && r->not_recycled.count && !task_was_cancelled(t) && repo_path() && !strcmp(repo_path(), r->repo)) {
        refused_ask(r);
        return;
    }
    if (!t->ok) changes_task_error("Discarding changes failed", t, nullptr);
    chg_discard_req_free(r);
}

void discard_refused_dev(u32 index) {
    ChgSet* set = changes_set();
    if (!set || index >= set->files.count || !repo_path()) return;
    ChgDiscardReq* r = chg_discard_req(repo_path());
    if (!r) return;
    const ChgFile& f = set->files.data[index];
    chg_discard_add(r, chg_str(set, f.path), nullptr, f.status);
    vec_push(&r->not_recycled, 0u);
    refused_ask(r);
}

static void discard_lines_work(TaskCtx* t) {
    bool stale = false;
    t->ok = chg_discard_lines_run((ChgDiscardLinesReq*)t->user, &stale, &t->err);
}
static void discard_lines_done(TaskCtx* t) {
    ChgDiscardLinesReq* r = (ChgDiscardLinesReq*)t->user;
    if (!t->ok) changes_task_error("Discarding lines failed", t, "git apply -R");
    vec_free(&r->bits);
    free(r);
}

static void discard_clear() {
    chg_discard_req_free(s_discard.files);
    if (s_discard.lines) {
        vec_free(&s_discard.lines->bits);
        free(s_discard.lines);
    }
    s_discard = {};
}

static void discard_run() {
    if (s_discard.files) {
        s_discard.files->permanent = s_discard.permanent;
        if (start_write("Discarding changes", discard_files_work, discard_files_done, s_discard.files)) s_discard.files = nullptr;
    } else if (s_discard.lines) {
        if (start_write("Discarding lines", discard_lines_work, discard_lines_done, s_discard.lines)) s_discard.lines = nullptr;
    }
    discard_clear();
}

// Opens the confirmation, or runs right away when the user turned confirmations off (never for permanent deletes).
static void discard_open_or_run() {
    if (!g_settings.confirm_discard && !s_discard.permanent) {
        discard_run();
        return;
    }
    s_discard.open = true;
}

void discard_files_ask(const u32* indices, u32 count) {
    ChgSet* set = changes_set();
    if (!set || !count || !repo_path()) return;
    discard_clear();
    s_discard.files = chg_discard_req(repo_path());
    if (!s_discard.files) return;
    u32 n = 0, shown = 0;
    for (u32 k = 0; k < count; ++k) {
        if (indices[k] >= set->files.count) continue;
        const ChgFile& f = set->files.data[indices[k]];
        chg_discard_add(s_discard.files, chg_str(set, f.path), f.old_path ? chg_str(set, f.old_path) : nullptr, f.status);
        if (shown < 8) {
            const u32 len = (u32)strlen(s_discard.list);
            snprintf(s_discard.list + len, sizeof(s_discard.list) - len, "%s%s", len ? "\n" : "", chg_str(set, f.path));
            ++shown;
        }
        ++n;
    }
    if (!n) { discard_clear(); return; }
    if (n > shown) {
        const u32 len = (u32)strlen(s_discard.list);
        snprintf(s_discard.list + len, sizeof(s_discard.list) - len, "\n... and %u more", n - shown);
    }
    const bool recycles = chg_discard_recycles(s_discard.files);
    s_discard.permanent = recycles && !chg_recycle_available(repo_path());
    if (n == set->files.count && n > 1) snprintf(s_discard.title, sizeof(s_discard.title), "Discard all changes?");
    else snprintf(s_discard.title, sizeof(s_discard.title), "Discard changes?");
    if (n == 1) snprintf(s_discard.text, sizeof(s_discard.text), "Are you sure you want to discard all changes to:");
    else snprintf(s_discard.text, sizeof(s_discard.text), "Are you sure you want to discard all changes to these %u files?", n);
    discard_open_or_run();
}

void discard_all_ask() {
    ChgSet* set = changes_set();
    if (!set || !set->files.count) return;
    Vec<u32> all = {};
    for (u32 i = 0; i < set->files.count; ++i) vec_push(&all, i);
    discard_files_ask(all.data, all.count);
    vec_free(&all);
}

void discard_lines_ask(u32 index, const DiffSelection* lines, const char* what) {
    ChgSet* set = changes_set();
    if (!set || index >= set->files.count || !repo_path()) return;
    const ChgFile& f = set->files.data[index];
    if (!f.diff || !diff_sel_count(lines, f.diff)) return;
    discard_clear();
    ChgDiscardLinesReq* r = (ChgDiscardLinesReq*)calloc(1, sizeof(ChgDiscardLinesReq));
    if (!r) return;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    snprintf(r->path, sizeof(r->path), "%s", chg_str(set, f.path));
    if (f.old_path) snprintf(r->old_path, sizeof(r->old_path), "%s", chg_str(set, f.old_path));
    r->untracked = f.status == DFS_UNTRACKED;
    r->hash = f.hash;
    r->line_count = f.diff->lines.count;
    for (u32 b = 0; b < lines->bits.count; ++b) vec_push(&r->bits, lines->bits.data[b]);
    s_discard.lines = r;
    const u32 n = diff_sel_count(lines, f.diff);
    snprintf(s_discard.title, sizeof(s_discard.title), "Discard %s?", what);
    snprintf(s_discard.text, sizeof(s_discard.text), "Are you sure you want to discard %s (%u changed line%s) in:", what, n, n == 1 ? "" : "s");
    snprintf(s_discard.list, sizeof(s_discard.list), "%s", r->path);
    discard_open_or_run();
}

static void discard_dialog() {
    if (!s_discard.open && !ImGui::IsPopupOpen("##discard")) {
        if (s_discard.files || s_discard.lines) discard_clear();
        return;
    }
    if (!ui_modal_begin("##discard", s_discard.title, &s_discard.open, ui_px(500))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(s_discard.text);
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ImGui::PushFont(g_fonts.mono, theme_font_size(0.9333f));
    ImGui::TextColored(g_pal.on_surface_variant, "%s", s_discard.list);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ImGui::PushTextWrapPos(0.0f);
    if (s_discard.recycle_refused)
        ImGui::TextColored(g_pal.error, "Deleted files can't be restored. The other changes are discarded only when you continue.");
    else if (s_discard.permanent)
        ImGui::TextColored(g_pal.error, "This drive has no Recycle Bin: new and untracked files will be deleted permanently.");
    else if (s_discard.files && chg_discard_recycles(s_discard.files))
        ImGui::TextColored(g_pal.on_surface_variant, "New and untracked files go to the Recycle Bin. Changes to tracked files can't be recovered.");
    else
        ImGui::TextColored(g_pal.on_surface_variant, "Discarded changes can't be recovered.");
    ImGui::PopTextWrapPos();
    if (!s_discard.permanent) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
        ImGui::Checkbox("Don't ask me again", &s_discard.dont_ask);
    }
    static const char* const buttons[] = { "Cancel", "Discard changes" };
    static const char* const buttons_perm[] = { "Cancel", "Delete permanently" };
    const i32 b = ui_modal_buttons(s_discard.permanent ? buttons_perm : buttons, 2, 1, 0, true, true);
    ui_modal_end();
    if (b == 1) {
        if (s_discard.dont_ask) {
            g_settings.confirm_discard = false;
            settings_dirty();
        }
        discard_run();
    } else if (b == 0) {
        discard_clear();
    }
}

// ---- ignore / open --------------------------------------------------------------------------------------------

namespace {
struct ChgIgnoreReq {
    char repo[1024];
    bool by_extension;
    Vec<char> text;
    Vec<u32> paths;
};
}  // namespace

static void ignore_work(TaskCtx* t) {
    ChgIgnoreReq* r = (ChgIgnoreReq*)t->user;
    Vec<const char*> list = {};
    for (u32 i = 0; i < r->paths.count; ++i) vec_push(&list, (const char*)r->text.data + r->paths.data[i]);
    t->ok = chg_ignore_run(r->repo, list.data, list.count, r->by_extension, &t->err);
    vec_free(&list);
}
static void ignore_done(TaskCtx* t) {
    ChgIgnoreReq* r = (ChgIgnoreReq*)t->user;
    if (!t->ok) changes_task_error("Could not update .gitignore", t, nullptr);
    vec_free(&r->text);
    vec_free(&r->paths);
    free(r);
}

void ignore_files(const char* const* paths, u32 count, bool by_extension) {
    if (!repo_path() || !count) return;
    ChgIgnoreReq* r = (ChgIgnoreReq*)calloc(1, sizeof(ChgIgnoreReq));
    if (!r) return;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    r->by_extension = by_extension;
    for (u32 i = 0; i < count; ++i) vec_push(&r->paths, git_text_add_str(&r->text, paths[i]));
    if (!start_write("Updating .gitignore", ignore_work, ignore_done, r)) {
        vec_free(&r->text);
        vec_free(&r->paths);
        free(r);
    }
}

// The shell's default program for a working file. Programs and scripts from the repository (AssocIsDangerous: .exe,
// .bat, .js, .lnk, ...) are refused: opening them would run them.
void open_default_program(const char* path) {
    wchar_t w[2048];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path)) return;
    const wchar_t* ext = PathFindExtensionW(w);
    if (!ext || !ext[0] || AssocIsDangerous(ext)) {
        ui_error_show("Not opened", "This file type runs as a program or script, so it is not opened with its default program. "
                                    "Use \"Show in Explorer\" or your editor instead.", nullptr);
        return;
    }
    const HINSTANCE h = ShellExecuteW(nullptr, L"open", w, nullptr, nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)h <= 32) {
        char msg[1200];
        snprintf(msg, sizeof(msg), "Windows has no default program for \"%s\" (error %d).", path, (int)(INT_PTR)h);
        ui_error_show("Could not open the file", msg, nullptr);
    }
}

// ---- undo last commit ---------------------------------------------------------------------------------------

namespace {
struct ChgUndoReq {
    char repo[1024];
    GitCommitUndo undo;
};
}  // namespace

static void undo_work(TaskCtx* t) {
    ChgUndoReq* r = (ChgUndoReq*)t->user;
    t->ok = chg_undo_run(r->repo, &r->undo, &t->err);
}
static void undo_done(TaskCtx* t) {
    ChgUndoReq* r = (ChgUndoReq*)t->user;
    if (t->ok) {
        commit_forget_last();
        if (r->undo.message.data) commit_box_set_message(r->undo.message.data);
    } else {
        changes_task_error("Undo failed", t, "git reset --soft HEAD^");
    }
    git_commit_undo_free(&r->undo);
    free(r);
}

void undo_last_commit() {
    if (!repo_path()) return;
    ChgUndoReq* r = (ChgUndoReq*)calloc(1, sizeof(ChgUndoReq));
    if (!r) return;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    if (!start_write("Undoing the last commit", undo_work, undo_done, r)) free(r);
}

// ---- identity prompt -------------------------------------------------------------------------------------------

namespace {
struct ChgIdentityDialog {
    bool open;
    bool retry;                 // commit again after saving
    bool global;
    bool saving;
    char name[256];
    char email[256];
    char from_gh[160];          // "Filled in from your GitHub account (login)."
    u32 gh_seq;
};
struct ChgGhUserReq {
    u32 seq;
    char host[256];
    GhUser user;
    char noreply[256];
};
struct ChgIdentityReq {
    char repo[1024];
    bool global, retry;
    char name[256];
    char email[256];
};
}  // namespace
static ChgIdentityDialog s_ident;

static void gh_user_work(TaskCtx* t) {
    ChgGhUserReq* r = (ChgGhUserReq*)t->user;
    t->ok = gh_user_get(r->host, &t->cancel, &r->user, &t->err);
    if (t->ok) gh_user_noreply_email(&r->user, r->host, r->noreply, sizeof(r->noreply));
}
static void gh_user_done(TaskCtx* t) {
    ChgGhUserReq* r = (ChgGhUserReq*)t->user;
    if (t->ok && r->seq == s_ident.gh_seq && s_ident.open) {
        bool used = false;
        if (!s_ident.name[0]) {
            snprintf(s_ident.name, sizeof(s_ident.name), "%s", r->user.name[0] ? r->user.name : r->user.login);
            used = true;
        }
        if (!s_ident.email[0]) {
            snprintf(s_ident.email, sizeof(s_ident.email), "%s", r->user.email[0] ? r->user.email : r->noreply);
            used = true;
        }
        if (used) snprintf(s_ident.from_gh, sizeof(s_ident.from_gh), "Filled in from your GitHub account (%s).", r->user.login);
    }
    free(r);
}

void identity_prompt_open(bool retry_commit) {
    const RepoSnap* s = repo_snap();
    s_ident = {};
    s_ident.open = true;
    s_ident.retry = retry_commit;
    s_ident.global = true;
    if (s) {
        snprintf(s_ident.name, sizeof(s_ident.name), "%s", s->identity.name);
        snprintf(s_ident.email, sizeof(s_ident.email), "%s", s->identity.email);
    }
    if (s_ident.name[0] && s_ident.email[0]) return;
    // Prefill from the gh account of this repository's host (github.com otherwise) when gh is signed in there.
    const RepoGitHub* g = repo_github();
    const char* host = g && g->parsed && g->is_github ? g->url.host : "github.com";
    const GhAuthStatus* auth = repo_gh_auth();
    if (!auth || !gh_auth_active(auth, host)) return;
    ChgGhUserReq* r = (ChgGhUserReq*)calloc(1, sizeof(ChgGhUserReq));
    if (!r) return;
    r->seq = ++s_ident.gh_seq;
    snprintf(r->host, sizeof(r->host), "%s", host);
    const TaskDesc d = { "Reading your GitHub profile", nullptr, TASK_READ, gh_user_work, gh_user_done, r };
    if (!task_start(&d)) free(r);
}

static void identity_work(TaskCtx* t) {
    ChgIdentityReq* r = (ChgIdentityReq*)t->user;
    t->ok = chg_identity_set(r->repo, r->global, r->name, r->email, &t->err);
}
static void identity_done(TaskCtx* t) {
    ChgIdentityReq* r = (ChgIdentityReq*)t->user;
    s_ident.saving = false;
    if (t->ok) {
        s_ident.open = false;
        repo_refresh();
        if (r->retry) commit_retry();
    } else {
        changes_task_error("Could not save your name and email", t, "git config");
    }
    free(r);
}

static void identity_dialog() {
    if (!ui_modal_begin("##identity", "Set your name and email", &s_ident.open, ui_px(480))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(s_ident.retry ? "Git needs your name and email to make the commit. They are written into every commit you make."
                                         : "Git writes your name and email into every commit you make.");
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(6)));
    const f32 lw = ui_px(70);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Name");
    ImGui::SameLine(lw);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##name", "Your Name", s_ident.name, sizeof(s_ident.name));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Email");
    ImGui::SameLine(lw);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##email", "you@example.com", s_ident.email, sizeof(s_ident.email));
    if (s_ident.from_gh[0]) ImGui::TextColored(g_pal.on_surface_variant, "%s", s_ident.from_gh);
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    if (ImGui::RadioButton("For all repositories (global git config)", s_ident.global)) s_ident.global = true;
    if (ImGui::RadioButton("Only for this repository", !s_ident.global)) s_ident.global = false;
    static const char* const buttons[] = { "Cancel", "Save" };
    const bool valid = s_ident.name[0] && strchr(s_ident.email, '@') && !s_ident.saving;
    const i32 b = ui_modal_buttons(buttons, 2, 1, 0, valid, false, 1u << 1);
    ui_modal_end();
    if (b == 1 && valid && repo_path()) {
        ChgIdentityReq* r = (ChgIdentityReq*)calloc(1, sizeof(ChgIdentityReq));
        if (!r) return;
        snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
        r->global = s_ident.global;
        r->retry = s_ident.retry;
        snprintf(r->name, sizeof(r->name), "%s", s_ident.name);
        snprintf(r->email, sizeof(r->email), "%s", s_ident.email);
        if (start_write("Saving your name and email", identity_work, identity_done, r)) s_ident.saving = true;
        else free(r);
    }
}

void changes_dialogs_draw() {
    discard_dialog();
    identity_dialog();
}
