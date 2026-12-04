// Changes tab: changed files with per-file / per-line selection, the selected file's diff, discard, stash
// (Phase 2 F owns this file). Foundation state: the snapshot's status entries (read-only checkboxes) and the
// selected file's diff, loaded on a read task and shown without line selection.
#include "app/app.h"
#include "app/diff_view.h"
#include "app/file_list.h"
#include "app/hotkeys.h"
#include "app/repo.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/views.h"
#include "app/widgets.h"
#include "git/diff.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FileListState s_list = { -1 };
static u32 s_list_gen;                  // snapshot the selection was matched against
static char s_sel_path[1024];           // selected path, kept across refreshes
static DiffFile* s_diff;                // diff of s_diff_path (null: none / loading)
static char s_diff_path[1024];
static u32 s_diff_gen;                  // snapshot it was loaded for
static u32 s_diff_token;                // the latest request; older results are dropped
static bool s_diff_loading, s_show_anyway;
static DiffViewState s_dv;

static u8 badge_of(const GitStatusEntry& e) {
    switch (e.kind) {
        case GSK_UNTRACKED: return BADGE_UNTRACKED;
        case GSK_UNMERGED: return BADGE_CONFLICTED;
        case GSK_RENAME: return BADGE_RENAMED;
        case GSK_COPY: return BADGE_COPIED;
        case GSK_IGNORED: return BADGE_IGNORED;
        default: break;
    }
    const u8 s = e.worktree_state != GFS_UNMODIFIED ? e.worktree_state : e.index_state;
    switch (s) {
        case GFS_ADDED: return BADGE_ADDED;
        case GFS_DELETED: return BADGE_DELETED;
        case GFS_TYPECHANGE: return BADGE_TYPECHANGE;
        case GFS_RENAMED: return BADGE_RENAMED;
        case GFS_COPIED: return BADGE_COPIED;
        default: return BADGE_MODIFIED;
    }
}

u32 changes_count() {
    const RepoSnap* s = repo_snap();
    return s ? s->status.entries.count : 0;
}

static void file_get(void*, u32 i, FileListItem* out) {
    const RepoSnap* s = repo_snap();
    const GitStatusEntry& e = s->status.entries.data[i];
    out->path = git_status_str(&s->status, e.path);
    out->old_path = e.orig_path ? git_status_str(&s->status, e.orig_path) : nullptr;
    out->badge = badge_of(e);
    out->check = CHECK_ON;
}

// ---- diff loading ---------------------------------------------------------------------------------------------

namespace {
struct ChangesDiffReq {
    u32 token;
    char repo[1024];
    char path[1024];
    char old_path[1024];
    bool untracked;
    DiffOpts opts;
};
}  // namespace

static void diff_free_ptr(DiffFile* f) {
    if (!f) return;
    diff_file_free(f);
    free(f);
}

static void diff_work(TaskCtx* t) {
    ChangesDiffReq* r = (ChangesDiffReq*)t->user;
    DiffFile* f = (DiffFile*)calloc(1, sizeof(DiffFile));
    if (!f) return;
    t->payload = f;
    t->ok = r->untracked ? git_diff_untracked(r->repo, r->path, &r->opts, f, &t->err)
                         : git_diff_worktree(r->repo, r->path, r->old_path[0] ? r->old_path : nullptr, &r->opts, f, &t->err);
}

static void diff_done(TaskCtx* t) {
    ChangesDiffReq* r = (ChangesDiffReq*)t->user;
    DiffFile* f = (DiffFile*)t->payload;
    if (r->token == s_diff_token) {
        s_diff_loading = false;
        diff_free_ptr(s_diff);
        s_diff = f;
        f = nullptr;
        snprintf(s_diff_path, sizeof(s_diff_path), "%s", r->path);
    }
    diff_free_ptr(f);
    free(r);
}

static void load_diff(const RepoSnap* s, const GitStatusEntry& e) {
    ChangesDiffReq* r = (ChangesDiffReq*)calloc(1, sizeof(ChangesDiffReq));
    if (!r || !repo_path()) { free(r); return; }
    r->token = ++s_diff_token;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    snprintf(r->path, sizeof(r->path), "%s", git_status_str(&s->status, e.path));
    if (e.orig_path) snprintf(r->old_path, sizeof(r->old_path), "%s", git_status_str(&s->status, e.orig_path));
    r->untracked = e.kind == GSK_UNTRACKED;
    r->opts.ignore_whitespace = g_settings.diff_hide_whitespace;
    r->opts.context = -1;
    r->opts.max_bytes = s_show_anyway ? 0 : 5 * MiB;
    r->opts.max_lines = s_show_anyway ? 0 : 200000;
    const TaskDesc d = { "Loading diff", repo_path(), TASK_READ, diff_work, diff_done, r };
    if (task_start(&d)) {
        s_diff_loading = true;
        s_diff_gen = s->gen;
    } else {
        free(r);
    }
}

// ---- views ------------------------------------------------------------------------------------------------------

// Keeps the selection on the same path across refreshes and reloads the diff when the file or snapshot changed.
static void sync_selection(const RepoSnap* s) {
    if (s->gen != s_list_gen) {
        s_list_gen = s->gen;
        i32 found = -1;
        for (u32 i = 0; i < s->status.entries.count && s_sel_path[0]; ++i)
            if (!strcmp(git_status_str(&s->status, s->status.entries.data[i].path), s_sel_path)) { found = (i32)i; break; }
        if (found < 0 && s->status.entries.count) found = s_list.selected >= 0 && s_list.selected < (i32)s->status.entries.count ? s_list.selected : 0;
        s_list.selected = found;
    }
    if (s_list.selected < 0) {
        s_sel_path[0] = 0;
        return;
    }
    const GitStatusEntry& e = s->status.entries.data[s_list.selected];
    const char* path = git_status_str(&s->status, e.path);
    if (strcmp(path, s_sel_path) != 0) {
        snprintf(s_sel_path, sizeof(s_sel_path), "%s", path);
        s_show_anyway = false;
        load_diff(s, e);
    } else if (s_diff_gen != s->gen && !s_diff_loading) {
        load_diff(s, e);
    }
}

void changes_sidebar() {
    const RepoSnap* s = repo_snap();
    const u32 n = s ? s->status.entries.count : 0;
    if (s) sync_selection(s);
    const FileListDesc d = { n, file_get, nullptr, nullptr, true, true, n ? CHECK_ON : CHECK_OFF,
                             s ? "No local changes" : "Loading..." };
    const FileListResult r = file_list_draw("##changes", &d, &s_list, ImGui::GetContentRegionAvail());
    if (r.selection_changed && s) sync_selection(s);
}

static void show_anyway(void*) {
    const RepoSnap* s = repo_snap();
    if (!s || s_list.selected < 0) return;
    s_show_anyway = true;
    load_diff(s, s->status.entries.data[s_list.selected]);
}

void changes_content() {
    const RepoSnap* s = repo_snap();
    if (!s || !s->status.entries.count) {
        char k0[32], k1[32], k2[32];
        const UiEmptyAction actions[] = {
            { "Open the repository in your editor", nullptr, cmd_keys(CMD_OPEN_EDITOR, k0, sizeof(k0)), ICON_FILE },
            { "View the files in Explorer", nullptr, cmd_keys(CMD_SHOW_IN_EXPLORER, k1, sizeof(k1)), ICON_FOLDER },
            { "Open a terminal here", nullptr, cmd_keys(CMD_OPEN_SHELL, k2, sizeof(k2)), ICON_CHEVRON_RIGHT },
        };
        const char* title = s ? "No local changes" : "Loading...";
        switch (ui_empty_state(ICON_CHECK, title, s ? "There are no uncommitted changes in this repository." : nullptr, actions, s ? 3 : 0)) {
            case 0: cmd_open_editor(); break;
            case 1: cmd_show_in_explorer(); break;
            case 2: cmd_open_shell(); break;
            default: break;
        }
        return;
    }
    if (s_list.selected < 0 || s_list.selected >= (i32)s->status.entries.count) {
        ui_empty_state(ICON_FILE, "No file selected", nullptr, nullptr, 0);
        return;
    }
    const GitStatusEntry& e = s->status.entries.data[s_list.selected];
    const bool current = s_diff && !strcmp(s_diff_path, s_sel_path);
    const u8 changed = diff_view_header(s_sel_path, e.orig_path ? git_status_str(&s->status, e.orig_path) : nullptr, badge_of(e),
                                        current ? s_diff->added : 0, current ? s_diff->removed : 0);
    if (changed & DVH_WHITESPACE) load_diff(s, e);
    if (!current) {
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(a.x + ui_px(16), a.y + ui_px(16)), ui_col(g_pal.on_surface_variant),
                                            s_diff_loading ? "Loading the diff..." : "The diff couldn't be loaded.");
        return;
    }
    DiffViewOpts o = {};
    o.file = s_diff;
    o.split = g_settings.diff_split;
    o.selectable = false;
    o.show_anyway = show_anyway;
    diff_view_draw("##changes_diff", &o, &s_dv, ImGui::GetContentRegionAvail());
}

void changes_banners() {
    const RepoSnap* s = repo_snap();
    if (!s || repo_state() != REPO_READY) return;
    char text[700];
    static const char* const op_names[] = { "", "A merge", "A rebase", "Applying patches", "A cherry-pick", "A revert" };
    if (s->state.op != GIT_OP_NONE && s->state.op < ARRAY_COUNT(op_names)) {
        int n = snprintf(text, sizeof(text), "%s is in progress", op_names[s->state.op]);
        if (s->state.op == GIT_OP_REBASE && s->state.total) n += snprintf(text + n, sizeof(text) - n, " (step %u of %u)", s->state.step, s->state.total);
        if (s->status.conflicted)
            snprintf(text + n, sizeof(text) - n, ". %u conflicted file%s to resolve.", s->status.conflicted, s->status.conflicted == 1 ? "" : "s");
        else
            snprintf(text + n, sizeof(text) - n, ". No conflicts left: it can be continued.");
        ui_banner("##op", s->status.conflicted ? BANNER_WARN : BANNER_INFO, text, nullptr, 0, false);
    } else if (s->status.conflicted) {
        snprintf(text, sizeof(text), "%u conflicted file%s to resolve.", s->status.conflicted, s->status.conflicted == 1 ? "" : "s");
        ui_banner("##conflicts", BANNER_WARN, text, nullptr, 0, false);
    }
    if (s->our_stash >= 0 && (u32)s->our_stash < s->stashes.entries.count) {
        static bool hidden;
        char ago[64];
        snprintf(text, sizeof(text), "You have stashed changes on this branch (%s).",
                 ui_time_ago(s->stashes.entries.data[s->our_stash].time, ago, sizeof(ago)));
        static const char* const actions[] = { "Restore", "Discard" };
        if (!hidden) {
            const i32 r = ui_banner("##stash", BANNER_INFO, text, actions, 2, true);
            if (r == 0) app_todo("Restoring stashed changes");
            if (r == 1) app_todo("Discarding stashed changes");
            if (r == BANNER_CLOSE) hidden = true;
        }
    }
    if (!s->identity.name[0] || !s->identity.email[0]) {
        static const char* const actions[] = { "Set name and email" };
        if (ui_banner("##identity", BANNER_WARN, "Git doesn't know your name and email yet: commits need them.", actions, 1, false) == 0)
            cmd_repo_settings();
    }
    if (repo_error()[0]) {
        snprintf(text, sizeof(text), "Refreshing failed: %s", repo_error());
        if (ui_banner("##refresh_err", BANNER_ERROR, text, nullptr, 0, false) == 0) repo_refresh();
    } else if (s->partial_error[0]) {
        snprintf(text, sizeof(text), "Some repository information could not be read: %s", s->partial_error);
        ui_banner("##partial", BANNER_WARN, text, nullptr, 0, false);
    }
}

void changes_dialogs() {}
void cmd_discard_all() { app_todo("Discard all changes"); }
void cmd_stash_all() { app_todo("Stash all changes"); }
void cmd_show_stash() { app_todo("Stashed changes"); }
