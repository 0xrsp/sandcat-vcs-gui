// The navigation pane's real sections (nav.h) over the settings' repository list and the current snapshot:
// repositories (grouped by GitHub owner), local branches, remotes with their branches, tags, stashes and worktrees,
// with their context menus and actions (git work through toolbar_logic / history_logic / nav_logic task bodies), and
// the stash shown in the right pane.
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/history.h"
#include "app/hotkeys.h"
#include "app/icons.h"
#include "app/modal.h"
#include "app/nav.h"
#include "app/nav_logic.h"
#include "app/settings.h"
#include "app/shell_quote.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include "zc/vec.h"
#include "gh/gh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// "now", "5m", "3h", "2d", ... (detail column: short so the names keep the width).
static const char* short_age(i64 t, char* buf, u32 cap) { return t > 0 ? ui_time_short(t, buf, cap) : ""; }

static void menu_title(const char* text) {
    ImGui::TextDisabled("%s", text);
    ImGui::Separator();
}

// ---- repository list metadata (GitHub owner per repository, read on a task) --------------------------------------------

namespace {
struct NavRepoMeta {
    char path[1024];
    char owner[128];
    char web[600];          // https://host/owner/name, "" when origin isn't on GitHub
    char common[1024];      // shared git dir ("" unknown): worktrees of one repository have the same
    bool linked;            // a linked worktree (listed under its main worktree when that is listed too)
};
struct NavMetaReq {
    u32 count;
    char paths[REPOS_MAX][1024];
    char urls[REPOS_MAX][512];
    char common[REPOS_MAX][1024];
    bool linked[REPOS_MAX];
};
}  // namespace

static NavRepoMeta s_meta[REPOS_MAX];
static u32 s_meta_count;
static bool s_meta_dirty = true, s_meta_loading;

void toolbar_repo_meta_reload() { s_meta_dirty = true; }

// GitHub owner and web page of a remote URL (github.com or a host gh is signed in to); false otherwise.
static bool github_of_url(const char* url, char* owner, u32 owner_cap, char* web, u32 web_cap) {
    GhRemoteUrl u;
    if (owner_cap) owner[0] = 0;
    if (web_cap) web[0] = 0;
    if (!url || !gh_remote_url_parse(url, &u)) return false;
    const GhAuthStatus* auth = repo_gh_auth();
    if (_stricmp(u.host, "github.com") && !(auth && gh_auth_knows_host(auth, u.host))) return false;
    if (owner_cap) snprintf(owner, owner_cap, "%s", u.owner);
    if (web_cap && !gh_url_html(u.host, u.owner, u.name, web, web_cap)) web[0] = 0;
    return true;
}

static bool owner_of_url(const char* url, char* owner, u32 cap) { return github_of_url(url, owner, cap, nullptr, 0); }

// https://host/owner/name/tree/<branch> for `branch` on `remote` of the current repository; false when that remote
// isn't on GitHub.
static bool github_branch_url(const RepoSnap* s, const char* remote, const char* branch, char* out, u32 cap) {
    char web[600], eb[600];
    if (!s || !remote[0] || !branch[0] || !github_of_url(repo_remote_url(s, remote), nullptr, 0, web, sizeof(web)) || !web[0]) return false;
    return gh_url_encode(branch, true, eb, sizeof(eb)) && snprintf(out, cap, "%s/tree/%s", web, eb) < (int)cap;
}

// "View on GitHub" menu entry: shown only when the remote is on GitHub, disabled with a reason when `why` is set.
static void view_on_github_item(const char* url, const char* why) {
    ImGui::Separator();
    if (ImGui::MenuItem("View on GitHub", nullptr, false, !why)) app_open_url(url);
    if (why && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) theme_tooltip("%s", why);
}

static void meta_work(TaskCtx* t) {
    NavMetaReq* r = (NavMetaReq*)t->user;
    tb_read_origin_urls(r->paths, r->count, r->urls, &t->cancel);
    for (u32 i = 0; i < r->count && !t->cancel.load(std::memory_order_relaxed); ++i)
        if (!tb_repo_common_dir(r->paths[i], r->common[i], sizeof(r->common[i]), &r->linked[i])) r->common[i][0] = 0;
    t->ok = true;
}

static void meta_done(TaskCtx* t) {
    NavMetaReq* r = (NavMetaReq*)t->user;
    s_meta_loading = false;
    if (t->ok) {
        s_meta_count = r->count;
        for (u32 i = 0; i < r->count; ++i) {
            snprintf(s_meta[i].path, sizeof(s_meta[i].path), "%s", r->paths[i]);
            github_of_url(r->urls[i], s_meta[i].owner, sizeof(s_meta[i].owner), s_meta[i].web, sizeof(s_meta[i].web));
            snprintf(s_meta[i].common, sizeof(s_meta[i].common), "%s", r->common[i]);
            s_meta[i].linked = r->linked[i] && r->common[i][0];
        }
    }
    free(r);
}

static void meta_load() {
    if (s_meta_loading || !g_git.ok || !g_settings.repo_count) return;
    NavMetaReq* r = (NavMetaReq*)calloc(1, sizeof(NavMetaReq));
    if (!r) return;
    r->count = g_settings.repo_count;
    for (u32 i = 0; i < r->count; ++i) snprintf(r->paths[i], sizeof(r->paths[i]), "%s", g_settings.repos[i].path);
    const TaskDesc d = { "Reading repository remotes", "", TASK_READ, meta_work, meta_done, r };
    if (task_start(&d)) {
        s_meta_loading = true;
        s_meta_dirty = false;
    } else {
        free(r);
    }
}

static const NavRepoMeta* repo_meta(u32 i) {
    for (u32 k = 0; k < s_meta_count; ++k)
        if (!_stricmp(s_meta[k].path, g_settings.repos[i].path)) return &s_meta[k];
    return nullptr;
}

static const char* repo_owner(u32 i) {
    const RepoEntry& e = g_settings.repos[i];
    if ((i32)i == g_settings.selected_repo && repo_snap() && repo_state() == REPO_READY) {     // live: follows origin changes
        static char live[128];
        return owner_of_url(repo_remote_url(repo_snap(), "origin"), live, sizeof(live)) ? live : "";
    }
    for (u32 k = 0; k < s_meta_count; ++k)
        if (!_stricmp(s_meta[k].path, e.path)) return s_meta[k].owner;
    return "";
}

// Web page of repository i on GitHub ("" when its origin isn't on GitHub).
static const char* repo_web(u32 i) {
    const RepoEntry& e = g_settings.repos[i];
    if ((i32)i == g_settings.selected_repo && repo_snap() && repo_state() == REPO_READY) {
        static char live[600];
        return github_of_url(repo_remote_url(repo_snap(), "origin"), nullptr, 0, live, sizeof(live)) ? live : "";
    }
    for (u32 k = 0; k < s_meta_count; ++k)
        if (!_stricmp(s_meta[k].path, e.path)) return s_meta[k].web;
    return "";
}

// ---- repositories -------------------------------------------------------------------------------------------------------

static u32 s_repo_order[REPOS_MAX];
static u8 s_repo_depth[REPOS_MAX];      // 1: a linked worktree under its main worktree
static bool s_repo_linked[REPOS_MAX];
static char s_repo_names[REPOS_MAX][160];
static char s_repo_owners[REPOS_MAX][128];

static void repos_build() {
    if ((s_meta_dirty || s_meta_count != g_settings.repo_count) && !s_meta_loading) meta_load();
    static TbRepoKey keys[REPOS_MAX];
    static u8 sections[REPOS_MAX];
    static const char* names[64];
    const u32 n = g_settings.repo_count;
    for (u32 i = 0; i < n; ++i) {
        tb_path_leaf(g_settings.repos[i].path, s_repo_names[i], sizeof(s_repo_names[i]));
        snprintf(s_repo_owners[i], sizeof(s_repo_owners[i]), "%s", repo_owner(i));
        keys[i] = { s_repo_owners[i], g_settings.repos[i].alias[0] ? g_settings.repos[i].alias : s_repo_names[i] };
    }
    static u32 sorted[REPOS_MAX];
    static const char* common[REPOS_MAX];
    tb_repo_order(keys, n, sorted, sections, names, ARRAY_COUNT(names));
    for (u32 i = 0; i < n; ++i) {
        const NavRepoMeta* m = repo_meta(i);
        common[i] = m ? m->common : "";
        s_repo_linked[i] = m && m->linked;
    }
    tb_repo_group_worktrees(common, s_repo_linked, sorted, n, s_repo_order, s_repo_depth);
}

static void repo_item(u32 row, NavItem* out, bool) {
    const u32 i = s_repo_order[row];
    const RepoEntry& r = g_settings.repos[i];
    out->label = r.alias[0] ? r.alias : s_repo_names[i];
    out->key = r.path;
    out->detail = s_repo_owners[i];
    out->icon = ICON_REPO;
    out->current = (i32)i == g_settings.selected_repo;
    out->depth = s_repo_depth[row];
    if (!s_repo_linked[i]) return;
    out->icon = ICON_FOLDER;                // a linked worktree
    out->detail = nullptr;
    out->tip = r.path;
    if (!out->depth) {                      // its main worktree isn't listed
        out->badge = "worktree";
        out->tone = NAV_TONE_DIM;
    }
}

static void repo_open(u32 row) {
    const u32 i = s_repo_order[row];
    if ((i32)i == g_settings.selected_repo) return;
    g_settings.selected_repo = (i32)i;
    settings_dirty();
}

static void repo_menu(u32 row) {
    const u32 i = s_repo_order[row];
    const RepoEntry& r = g_settings.repos[i];
    menu_title(r.path);
    if (ImGui::MenuItem("Open", nullptr, false, (i32)i != g_settings.selected_repo)) repo_open(row);
    if (ImGui::MenuItem(r.alias[0] ? "Change alias..." : "Create alias...")) alias_dialog_open(i);
    if (r.alias[0] && ImGui::MenuItem("Remove alias")) {
        g_settings.repos[i].alias[0] = 0;
        settings_dirty();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Show in Explorer")) app_show_in_explorer(r.path);
    if (ImGui::MenuItem("Open in terminal")) app_open_shell(r.path);
    if (ImGui::MenuItem("Open in editor")) app_open_in_editor(r.path);
    if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(r.path);
    const char* web = repo_web(i);
    if (web[0]) view_on_github_item(web, nullptr);
    ImGui::Separator();
    if (ImGui::MenuItem("Remove from the list...")) remove_dialog_open(i);
}

static void repo_add() {}
static void repo_add_popup() {
    char k[32];
    if (ImGui::MenuItem("Clone repository...", cmd_keys(CMD_CLONE_REPO, k, sizeof(k)))) clone_dialog_open(CLONE_TAB_GITHUB, nullptr);
    if (ImGui::MenuItem("Create new repository...", cmd_keys(CMD_NEW_REPO, k, sizeof(k)))) create_dialog_open(nullptr, nullptr);
    if (ImGui::MenuItem("Add existing repository...", cmd_keys(CMD_ADD_REPO, k, sizeof(k)))) add_dialog_open(nullptr);
}

// ---- branches --------------------------------------------------------------------------------------------------------------

static Vec<u32> s_locals;               // indices into refs.branches
static char s_badge[64], s_age[32], s_tip[1200];

static const RepoSnap* snap() { return repo_state() == REPO_READY ? repo_snap() : nullptr; }

static const char* this_top() {
    const GitRepoInfo* info = repo_info();
    return info ? git_repo_str(info, info->toplevel) : "";
}

// The other worktree that has local branch b checked out ("" none): switching to it there is refused by git.
static const char* elsewhere(const RepoSnap* s, const GitBranch* b) { return s ? nav_branch_elsewhere(&s->refs, b, this_top()) : ""; }

// The worktree at `path` is listed with its folder gone (until it is pruned): nothing to open there.
static bool wt_missing(const RepoSnap* s, const char* path) {
    const i32 i = s ? git_wt_find(&s->worktrees, path) : -1;
    return i >= 0 && s->worktrees.items.data[i].prunable;
}

static const char* elsewhere_tip(const RepoSnap* s, const char* wt) {
    snprintf(s_tip, sizeof(s_tip), wt_missing(s, wt) ? "Checked out in the worktree at %s, whose folder is missing: prune it under WORKTREES"
                                                     : "Checked out in the worktree at %s",
             wt);
    return s_tip;
}

static void open_worktree_of(const RepoSnap* s, const char* wt) {
    if (!wt_missing(s, wt)) worktree_open_path(wt);
}

static const GitBranch* local_at(u32 row) {
    const RepoSnap* s = snap();
    return s && row < s_locals.count && s_locals.data[row] < s->refs.branches.count ? &s->refs.branches.data[s_locals.data[row]] : nullptr;
}

static void branch_item(u32 row, NavItem* out, bool want) {
    const RepoSnap* s = snap();
    const GitBranch* b = local_at(row);
    if (!b) return;
    out->label = git_refs_str(&s->refs, b->name);
    out->icon = ICON_BRANCH;
    out->current = b->is_head;
    if (!want) return;
    const char* wt = elsewhere(s, b);
    if (wt[0]) {
        out->badge = "worktree";
        out->tone = NAV_TONE_DIM;
        out->tip = elsewhere_tip(s, wt);
    } else if (b->is_head && s->status.has_ab && (s->status.ahead || s->status.behind)) {
        if (s->status.ahead && s->status.behind) snprintf(s_badge, sizeof(s_badge), "\xE2\x86\x91%u \xE2\x86\x93%u", s->status.ahead, s->status.behind);
        else if (s->status.ahead) snprintf(s_badge, sizeof(s_badge), "\xE2\x86\x91%u", s->status.ahead);
        else snprintf(s_badge, sizeof(s_badge), "\xE2\x86\x93%u", s->status.behind);
        out->badge = s_badge;
    } else if (b->upstream_gone) {
        out->badge = "gone";
        out->tone = NAV_TONE_WARN;
    } else if (!b->upstream && s->remotes.remotes.count) {
        out->badge = "local";       // not published
        out->tone = NAV_TONE_DIM;
    }
    out->detail = short_age(b->committer_time, s_age, sizeof(s_age));
}

static void branch_activate(u32 row) {
    const RepoSnap* s = snap();
    const GitBranch* b = local_at(row);
    if (!b || b->is_head) return;
    const char* wt = elsewhere(s, b);
    if (wt[0]) open_worktree_of(s, wt);
    else branch_switch(git_refs_str(&s->refs, b->name), false);
}

// Merge / squash / rebase / compare entries for another branch (local or remote).
static void merge_items(const RepoSnap* s, const char* name) {
    const char* cur = repo_branch_name(s);
    if (!cur[0] || s->status.initial || !strcmp(cur, name)) return;
    char label[400], esc[300];
    ui_label_esc(cur, esc, sizeof(esc));
    ImGui::Separator();
    snprintf(label, sizeof(label), "Merge into %s...", esc);
    if (ImGui::MenuItem(label)) branch_merge_open(TBB_MERGE, name);
    snprintf(label, sizeof(label), "Squash and merge into %s...", esc);
    if (ImGui::MenuItem(label)) branch_merge_open(TBB_SQUASH, name);
    snprintf(label, sizeof(label), "Rebase %s onto this...", esc);
    if (ImGui::MenuItem(label)) branch_merge_open(TBB_REBASE, name);
    snprintf(label, sizeof(label), "Compare with %s", esc);
    if (ImGui::MenuItem(label)) {
        g_app.tab = TAB_HISTORY;
        nav_content_close();
        compare_open(name);
    }
}

static void branch_menu(u32 row) {
    const RepoSnap* s = snap();
    const GitBranch* b = local_at(row);
    if (!b) return;
    const char* name = git_refs_str(&s->refs, b->name);
    menu_title(name);
    const char* wt = elsewhere(s, b);
    if (wt[0]) {
        if (ImGui::MenuItem("Open its worktree", nullptr, false, !wt_missing(s, wt))) worktree_open_path(wt);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) theme_tooltip("%s", elsewhere_tip(s, wt));
    } else if (ImGui::MenuItem("Switch to this branch", nullptr, false, !b->is_head)) {
        branch_switch(name, false);
    }
    if (ImGui::MenuItem("New branch from here...")) branch_new_open(name);
    if (ImGui::MenuItem("New worktree from here...")) worktree_new_open(name);
    merge_items(s, name);
    ImGui::Separator();
    const bool busy = sync_busy();
    if (b->upstream && !b->upstream_gone) {
        if (ImGui::MenuItem("Push", nullptr, false, !busy && s->remotes.remotes.count)) {
            if (b->is_head) cmd_push();
            else sync_start_branch(TBO_PUSH, name);
        }
    } else if (ImGui::MenuItem("Publish branch", nullptr, false, !busy && s->remotes.remotes.count)) {
        if (b->is_head) cmd_push();
        else sync_start_branch(TBO_PUBLISH_BRANCH, name);
    }
    if (ImGui::MenuItem("Rename...")) branch_rename_open(name);
    if (ImGui::MenuItem("Delete...", nullptr, false, !wt[0])) branch_delete_open(name);
    if (wt[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) theme_tooltip("%s: remove that worktree first.", elsewhere_tip(s, wt));
    ImGui::Separator();
    if (ImGui::MenuItem("Copy branch name")) ImGui::SetClipboardText(name);
    // The upstream's page; an unpublished branch shows the entry disabled when its would-be remote is on GitHub.
    char url[1300];
    const char* remote = git_refs_str(&s->refs, b->remote);
    const char* up = git_refs_str(&s->refs, b->upstream_name);
    const size_t n = strlen(remote);
    const bool tracked = b->upstream && !b->upstream_gone && n && !strncmp(up, remote, n) && up[n] == '/';
    if (tracked && github_branch_url(s, remote, up + n + 1, url, sizeof(url))) view_on_github_item(url, nullptr);
    else if (!tracked && github_branch_url(s, tbui_main_remote(s), name, url, sizeof(url)))
        view_on_github_item(url, b->upstream_gone ? "This branch is gone on the remote." : "This branch isn't published yet.");
}

static void branch_add() { branch_new_open(nullptr); }

// ---- remotes ---------------------------------------------------------------------------------------------------------------

namespace {
struct NavRemoteRow {
    bool group;
    u32 index;              // group: into remotes.remotes; else into refs.branches
};
}  // namespace
static Vec<NavRemoteRow> s_remote_rows;
static char s_remote_detail[256];

static void remotes_build(const RepoSnap* s) {
    s_remote_rows.count = 0;
    if (!s) return;
    for (u32 r = 0; r < s->remotes.remotes.count; ++r) {
        const char* rname = git_remotes_str(&s->remotes, s->remotes.remotes.data[r].name);
        vec_push(&s_remote_rows, NavRemoteRow{ true, r });
        for (u32 i = 0; i < s->refs.branches.count; ++i) {
            const GitBranch& b = s->refs.branches.data[i];
            if (b.remote_branch && !strcmp(git_refs_str(&s->refs, b.remote), rname)) vec_push(&s_remote_rows, NavRemoteRow{ false, i });
        }
    }
}

static void remote_item(u32 row, NavItem* out, bool want) {
    const RepoSnap* s = snap();
    if (!s || row >= s_remote_rows.count) return;
    const NavRemoteRow& r = s_remote_rows.data[row];
    if (r.group) {
        const GitRemote& rm = s->remotes.remotes.data[r.index];
        out->label = git_remotes_str(&s->remotes, rm.name);
        out->icon = ICONX_REMOTE;
        out->group = true;
        if (want) {
            GhRemoteUrl u;
            const char* url = git_remotes_str(&s->remotes, rm.fetch_url);
            out->detail = gh_remote_url_parse(url, &u) ? (snprintf(s_remote_detail, sizeof(s_remote_detail), "%s", u.host), s_remote_detail) : nullptr;
        }
        return;
    }
    const GitBranch& b = s->refs.branches.data[r.index];
    const char* full = git_refs_str(&s->refs, b.name);
    const char* rm = git_refs_str(&s->refs, b.remote);
    const size_t n = strlen(rm);
    out->label = !strncmp(full, rm, n) && full[n] == '/' ? full + n + 1 : full;
    out->key = full;
    out->icon = ICON_BRANCH;
    out->depth = 1;
    out->dim = nav_local_for_remote(&s->refs, full)[0] != 0;     // already has a local branch
    if (want) out->detail = short_age(b.committer_time, s_age, sizeof(s_age));
}

// The worktree that has the local branch of a remote branch checked out ("" none / this one).
static const char* remote_elsewhere(const RepoSnap* s, const char* local) {
    const u32 i = local[0] ? git_refs_find(&s->refs, local, false) : ~0u;
    return i == ~0u ? "" : elsewhere(s, &s->refs.branches.data[i]);
}

static void remote_checkout(const RepoSnap* s, const char* full) {
    const char* local = nav_local_for_remote(&s->refs, full);
    const char* wt = remote_elsewhere(s, local);
    if (wt[0]) {
        open_worktree_of(s, wt);
    } else if (local[0]) {
        if (strcmp(local, repo_branch_name(s))) branch_switch(local, false);
    } else {
        branch_switch(full, true);
    }
}

static void remote_activate(u32 row) {
    const RepoSnap* s = snap();
    if (!s || row >= s_remote_rows.count || s_remote_rows.data[row].group) return;
    remote_checkout(s, git_refs_str(&s->refs, s->refs.branches.data[s_remote_rows.data[row].index].name));
}

static void remote_menu(u32 row) {
    const RepoSnap* s = snap();
    if (!s || row >= s_remote_rows.count) return;
    const NavRemoteRow& r = s_remote_rows.data[row];
    if (r.group) {
        const GitRemote& rm = s->remotes.remotes.data[r.index];
        const char* name = git_remotes_str(&s->remotes, rm.name);
        const char* url = git_remotes_str(&s->remotes, rm.fetch_url);
        menu_title(url);
        char label[300], esc[260];
        snprintf(label, sizeof(label), "Fetch %s", ui_label_esc(name, esc, sizeof(esc)));
        if (ImGui::MenuItem(label, nullptr, false, !sync_busy())) sync_fetch_remote(name);
        if (ImGui::MenuItem("Copy URL")) ImGui::SetClipboardText(url);
        if (ImGui::MenuItem("Edit remotes...")) repo_settings_open(RSP_REMOTE);
        return;
    }
    const char* full = git_refs_str(&s->refs, s->refs.branches.data[r.index].name);
    menu_title(full);
    const char* local = nav_local_for_remote(&s->refs, full);
    const char* wt = remote_elsewhere(s, local);
    char label[400], esc[300];
    if (wt[0]) snprintf(label, sizeof(label), "Open the worktree of %s", ui_label_esc(local, esc, sizeof(esc)));
    else if (local[0]) snprintf(label, sizeof(label), "Switch to %s", ui_label_esc(local, esc, sizeof(esc)));
    else snprintf(label, sizeof(label), "Check out as a local branch");
    if (ImGui::MenuItem(label, nullptr, false, strcmp(local, repo_branch_name(s)) != 0)) remote_checkout(s, full);
    if (wt[0] && ImGui::IsItemHovered()) theme_tooltip("%s", elsewhere_tip(s, wt));
    if (ImGui::MenuItem("New branch from here...")) branch_new_open(full);
    if (ImGui::MenuItem("New worktree from here...")) worktree_new_open(full);
    merge_items(s, full);
    ImGui::Separator();
    if (ImGui::MenuItem("Copy branch name")) ImGui::SetClipboardText(full);
    const char* rm = git_refs_str(&s->refs, s->refs.branches.data[r.index].remote);
    const size_t n = strlen(rm);
    char url[1300];
    if (n && !strncmp(full, rm, n) && full[n] == '/' && github_branch_url(s, rm, full + n + 1, url, sizeof(url))) view_on_github_item(url, nullptr);
}

static void remote_add() { repo_settings_open(RSP_REMOTE); }

// ---- tags --------------------------------------------------------------------------------------------------------------------

namespace {
struct TagPushTask {
    NavTagPushReq req;
    char url[2048];
};
}  // namespace

static void tag_push_work(TaskCtx* t) {
    TagPushTask* r = (TagPushTask*)t->user;
    GitOpResult res;
    t->ok = nav_tag_push(&r->req, &t->cancel, task_progress_fn, t, &res, &t->err);
    t->payload = (void*)(uintptr_t)res.fail;
}

static void tag_push_done(TaskCtx* t) {
    TagPushTask* r = (TagPushTask*)t->user;
    if (!t->ok && !task_was_cancelled(t)) {
        char cmd[2300], remote[1100], ref[1100], full[300];
        snprintf(full, sizeof(full), "refs/tags/%s", r->req.name);
        sh_quote_arg(r->req.remote, remote, sizeof(remote));
        sh_quote_arg(full, ref, sizeof(ref));
        const bool has_cmd = remote[0] && ref[0] && snprintf(cmd, sizeof(cmd), "git push %s %s", remote, ref) < (int)sizeof(cmd);
        tbui_show_failure("Pushing the tag failed", (u8)(uintptr_t)t->payload, t->err.msg, r->url, has_cmd ? cmd : nullptr);
    }
    free(r);
}

static const GitTag* tag_at(u32 row) {
    const RepoSnap* s = snap();
    return s && row < s->tags.tags.count ? &s->tags.tags.data[row] : nullptr;
}

static void tag_item(u32 row, NavItem* out, bool want) {
    const RepoSnap* s = snap();
    const GitTag* t = tag_at(row);
    if (!t) return;
    out->label = git_tags_str(&s->tags, t->name);
    out->icon = ICONX_TAG;
    if (want) out->detail = short_age(t->time, s_age, sizeof(s_age));
}

static void tag_menu(u32 row) {
    const RepoSnap* s = snap();
    const GitTag* t = tag_at(row);
    if (!t) return;
    const char* name = git_tags_str(&s->tags, t->name);
    menu_title(name);
    HistOp op = {};
    snprintf(op.sha, sizeof(op.sha), "%s", git_tags_str(&s->tags, t->sha));
    snprintf(op.name, sizeof(op.name), "%s", name);
    if (ImGui::MenuItem("Check out (detached HEAD)...")) {
        op.kind = HOP_CHECKOUT;
        char text[400];
        snprintf(text, sizeof(text), "HEAD will be detached at %s: new commits made there belong to no branch until you create one.", name);
        history_confirm_op(&op, "Check out tag", text, "Check out", false);
    }
    if (ImGui::MenuItem("New branch from tag...")) branch_new_open(name);
    const char* remote = tbui_main_remote(s);
    char label[300], esc[260];
    snprintf(label, sizeof(label), "Push to %s", remote[0] ? ui_label_esc(remote, esc, sizeof(esc)) : "remote");
    if (ImGui::MenuItem(label, nullptr, false, remote[0] != 0)) {
        TagPushTask* r = (TagPushTask*)calloc(1, sizeof(TagPushTask));
        if (r) {
            snprintf(r->req.repo, sizeof(r->req.repo), "%s", repo_path() ? repo_path() : "");
            snprintf(r->req.remote, sizeof(r->req.remote), "%s", remote);
            snprintf(r->req.name, sizeof(r->req.name), "%s", name);
            snprintf(r->url, sizeof(r->url), "%s", repo_remote_url(s, remote));
            tbui_net_for_url(r->url, &r->req.net);
            char l[96];
            snprintf(l, sizeof(l), "Pushing tag %s", name);
            const TaskDesc d = { l, r->req.repo, TASK_WRITE, tag_push_work, tag_push_done, r };
            if (!task_start(&d)) free(r);
        }
    }
    if (ImGui::MenuItem("Delete...")) {
        op.kind = HOP_DELETE_TAG;
        char text[400];
        snprintf(text, sizeof(text), "Delete the tag %s? Only the local tag is deleted: a pushed tag stays on the remote.", name);
        history_confirm_op(&op, "Delete tag", text, "Delete", true);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Copy tag name")) ImGui::SetClipboardText(name);
}

// ---- stashes ---------------------------------------------------------------------------------------------------------------

static char s_shown_sha[72];            // stash shown in the right pane ("" none)
static char s_shown_repo[1024];
static bool s_drop_open;
static UiRepoBind s_drop_repo;          // the repository the stash to drop is of
static char s_drop_sha[72], s_drop_text[300];
static char s_stash_label[300];

static i32 stash_find(const RepoSnap* s, const char* sha) {
    for (u32 i = 0; s && sha[0] && i < s->stashes.entries.count; ++i)
        if (!strcmp(git_stash_str(&s->stashes, s->stashes.entries.data[i].sha), sha)) return (i32)i;
    return -1;
}

static const char* stash_title(const RepoSnap* s, const GitStashEntry& e, char* buf, u32 cap) {
    if (e.ours) snprintf(buf, cap, "Changes left on %s", git_stash_str(&s->stashes, e.our_branch));
    else snprintf(buf, cap, "%s", git_stash_str(&s->stashes, e.message));
    return buf;
}

static void stash_item(u32 row, NavItem* out, bool want) {
    const RepoSnap* s = snap();
    if (!s || row >= s->stashes.entries.count) return;
    const GitStashEntry& e = s->stashes.entries.data[row];
    out->label = stash_title(s, e, s_stash_label, sizeof(s_stash_label));
    out->key = git_stash_str(&s->stashes, e.sha);
    out->icon = ICONX_STASH;
    if (want) out->detail = short_age(e.time, s_age, sizeof(s_age));
}

static void stash_show(u32 row) {
    const RepoSnap* s = snap();
    if (!s || row >= s->stashes.entries.count) return;
    snprintf(s_shown_sha, sizeof(s_shown_sha), "%s", git_stash_str(&s->stashes, s->stashes.entries.data[row].sha));
    snprintf(s_shown_repo, sizeof(s_shown_repo), "%s", repo_path() ? repo_path() : "");
}

namespace {
struct StashTask {
    NavStashReq req;
};
}  // namespace

static void stash_work(TaskCtx* t) {
    StashTask* r = (StashTask*)t->user;
    GitOpResult* res = (GitOpResult*)calloc(1, sizeof(GitOpResult));
    GitOpResult tmp;
    t->ok = nav_stash_run(&r->req, res ? res : &tmp, &t->err);
    t->payload = res;
}

static void stash_done(TaskCtx* t) {
    StashTask* r = (StashTask*)t->user;
    GitOpResult* res = (GitOpResult*)t->payload;
    if (t->ok && res && res->outcome == GO_CONFLICTS) {
        g_app.tab = TAB_CHANGES;
        nav_content_close();
    } else if (!t->ok && !task_was_cancelled(t)) {
        static const char* const titles[] = { "Applying the stash failed", "Popping the stash failed", "Dropping the stash failed" };
        const char* msg = res && res->fail == GF_LOCAL_CHANGES
                              ? "Your uncommitted changes would be overwritten by the stash. Commit or stash them first."
                              : t->err.msg;
        ui_error_show(titles[r->req.op < 3 ? r->req.op : 0], msg, nullptr);
    }
    free(res);
    free(r);
}

static void stash_run(u8 op, u32 index, const char* sha) {
    StashTask* r = (StashTask*)calloc(1, sizeof(StashTask));
    if (!r) return;
    snprintf(r->req.repo, sizeof(r->req.repo), "%s", repo_path() ? repo_path() : "");
    r->req.op = op;
    r->req.index = index;
    snprintf(r->req.sha, sizeof(r->req.sha), "%s", sha);
    static const char* const labels[] = { "Applying the stash", "Popping the stash", "Dropping the stash" };
    const TaskDesc d = { labels[op < 3 ? op : 0], r->req.repo, TASK_WRITE, stash_work, stash_done, r };
    if (!task_start(&d)) free(r);
}

static void stash_drop_ask(const RepoSnap* s, u32 row) {
    const GitStashEntry& e = s->stashes.entries.data[row];
    char title[300];
    snprintf(s_drop_sha, sizeof(s_drop_sha), "%s", git_stash_str(&s->stashes, e.sha));
    snprintf(s_drop_text, sizeof(s_drop_text), "%s", stash_title(s, e, title, sizeof(title)));
    ui_repo_bind(&s_drop_repo);
    s_drop_open = true;
}

static void stash_menu(u32 row) {
    const RepoSnap* s = snap();
    if (!s || row >= s->stashes.entries.count) return;
    const GitStashEntry& e = s->stashes.entries.data[row];
    const char* sha = git_stash_str(&s->stashes, e.sha);
    char title[340];
    snprintf(title, sizeof(title), "stash@{%u}  %.10s", e.index, sha);
    menu_title(title);
    if (ImGui::MenuItem("Show")) stash_show(row);
    const bool blocked = s->state.op != 0;
    if (ImGui::MenuItem("Apply", nullptr, false, !blocked)) stash_run(NAV_STASH_APPLY, e.index, sha);
    if (ImGui::MenuItem("Pop (apply and drop)", nullptr, false, !blocked)) stash_run(NAV_STASH_POP, e.index, sha);
    if (ImGui::MenuItem("Drop...")) stash_drop_ask(s, row);
    ImGui::Separator();
    if (ImGui::MenuItem("Copy message")) ImGui::SetClipboardText(git_stash_str(&s->stashes, e.message));
}

static void stash_add() { cmd_stash_all(); }

void nav_pop_stash() {
    const RepoSnap* s = snap();
    if (!nav_can_pop_stash()) return;
    if (s->our_stash >= 0) {
        stash_restore();
        return;
    }
    const GitStashEntry& e = s->stashes.entries.data[0];
    stash_run(NAV_STASH_POP, e.index, git_stash_str(&s->stashes, e.sha));
}

bool nav_can_pop_stash() {
    const RepoSnap* s = snap();
    return s && s->stashes.entries.count && !s->state.op && !s->status.conflicted;
}

void cmd_pop_stash() { nav_pop_stash(); }

// ---- right pane: the selected stash -----------------------------------------------------------------------------------------

bool nav_content_active() {
    if (!s_shown_sha[0]) return false;
    const RepoSnap* s = snap();
    if (!s || !repo_path() || _stricmp(s_shown_repo, repo_path()) || stash_find(s, s_shown_sha) < 0) {
        if (s || !app_has_repo()) s_shown_sha[0] = 0;       // gone (popped / dropped / another repository)
        return false;
    }
    return true;
}

void nav_content_close() { s_shown_sha[0] = 0; }

i32 nav_stash_shown() {
    if (!nav_content_active()) return -1;
    return stash_find(snap(), s_shown_sha);
}

void nav_content() {
    const RepoSnap* s = snap();
    const i32 row = stash_find(s, s_shown_sha);
    if (row < 0) return;
    const GitStashEntry& e = s->stashes.entries.data[row];
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, h = theme_header_height();
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, g_pal.primary, theme_is_dark() ? 0.10f : 0.06f));
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(ImGuiCol_Border));
    icon_draw(dl, ICONX_STASH, ImVec2(floorf(a.x + theme_section_pad() + theme_icon_size() * 0.5f), floorf(a.y + h * 0.5f)), theme_icon_size(),
              ui_col(g_pal.primary));
    // Buttons from the right.
    static const char* const labels[] = { "Apply", "Pop", "Drop...", "Close" };
    const f32 gap = theme_gap();
    f32 bx = a.x + w - theme_section_pad();
    f32 xs[4];
    for (i32 i = 3; i >= 0; --i) {
        bx -= theme_tool_button_width(labels[i]);
        xs[i] = bx;
        bx -= gap;
    }
    char title[400], t2[300], ago[64];
    snprintf(title, sizeof(title), "stash@{%u}   %s   %s", e.index, stash_title(s, e, t2, sizeof(t2)), ui_time_ago(e.time, ago, sizeof(ago)));
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 tx = a.x + theme_section_pad() + theme_icon_size() + theme_gap();
    ui_text_ellipsis(dl, ImVec2(tx, floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), bx - tx - theme_gap(), title, ui_col(g_pal.on_surface));
    ImGui::PopFont();
    const bool blocked = s->state.op != 0;
    const char* sha = git_stash_str(&s->stashes, e.sha);
    for (u32 i = 0; i < 4; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(xs[i], floorf(a.y + (h - ImGui::GetFrameHeight()) * 0.5f)));
        const bool disabled = blocked && i < 2;
        if (disabled) ImGui::BeginDisabled();
        const bool pressed = theme_tool_button(labels[i]);
        if (disabled) ImGui::EndDisabled();
        if (!pressed) continue;
        if (i == 0) stash_run(NAV_STASH_APPLY, e.index, sha);
        if (i == 1) stash_run(NAV_STASH_POP, e.index, sha);
        if (i == 2) stash_drop_ask(s, (u32)row);
        if (i == 3) nav_content_close();
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(w, 0.0f));         // an item at the new cursor (the stash view may draw nothing while loading)
    if (s_shown_sha[0]) history_stash_view(e.index, sha);
}

void nav_dialogs() {
    ui_repo_keep(&s_drop_repo, &s_drop_open);
    if (!ui_modal_begin("##nav_drop", "Drop stash?", &s_drop_open, ui_px(420))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Drop \"%s\"?", s_drop_text);
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ui_form_hint("Its changes are gone afterwards (git can only find a dropped stash with fsck for a while).");
    ImGui::PopTextWrapPos();
    static const char* const buttons[] = { "Cancel", "Drop" };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) {
        const i32 i = stash_find(snap(), s_drop_sha);
        if (i >= 0) stash_run(NAV_STASH_DROP, snap()->stashes.entries.data[i].index, s_drop_sha);
    }
    ui_modal_end();
}

// ---- worktrees ------------------------------------------------------------------------------------------------------------

static char s_wt_label[256], s_wt_detail[300];

static const GitWt* wt_at(u32 row) {
    const RepoSnap* s = snap();
    return s && row < s->worktrees.items.count ? &s->worktrees.items.data[row] : nullptr;
}

static bool wt_is_this(const RepoSnap* s, const GitWt* w) { return git_wt_path_same(git_wt_str(&s->worktrees, w->path), this_top()); }

static void wt_item(u32 row, NavItem* out, bool want) {
    const RepoSnap* s = snap();
    const GitWt* w = wt_at(row);
    if (!w) return;
    const char* path = git_wt_str(&s->worktrees, w->path);
    tb_path_leaf(path, s_wt_label, sizeof(s_wt_label));
    out->label = s_wt_label[0] ? s_wt_label : path;
    out->key = path;
    out->icon = ICON_FOLDER;
    out->current = wt_is_this(s, w);
    out->dim = w->prunable;
    if (!want) return;
    const char* branch = git_wt_str(&s->worktrees, w->branch);
    if (branch[0]) snprintf(s_wt_detail, sizeof(s_wt_detail), "%s", branch);
    else if (w->bare) snprintf(s_wt_detail, sizeof(s_wt_detail), "bare");
    else snprintf(s_wt_detail, sizeof(s_wt_detail), "detached %.7s", git_wt_str(&s->worktrees, w->head));
    out->detail = s_wt_detail;
    if (w->prunable) {
        out->badge = "missing";
        out->tone = NAV_TONE_WARN;
    } else if (w->locked) {
        out->badge = "locked";
        out->tone = NAV_TONE_WARN;
    } else if (w->is_main && s->worktrees.items.count > 1) {
        out->badge = "main";
        out->tone = NAV_TONE_DIM;
    }
    const char* why = git_wt_str(&s->worktrees, w->prunable ? w->prune_reason : w->lock_reason);
    if ((w->prunable || w->locked) && why[0]) snprintf(s_tip, sizeof(s_tip), "%s\n%s: %s", path, w->prunable ? "Missing" : "Locked", why);
    else snprintf(s_tip, sizeof(s_tip), "%s", path);
    out->tip = s_tip;
}

static void wt_activate(u32 row) {
    const RepoSnap* s = snap();
    const GitWt* w = wt_at(row);
    if (w && !w->prunable && !w->bare && !wt_is_this(s, w)) worktree_open_path(git_wt_str(&s->worktrees, w->path));
}

static void wt_menu(u32 row) {
    const RepoSnap* s = snap();
    const GitWt* w = wt_at(row);
    if (!w) return;
    const char* path = git_wt_str(&s->worktrees, w->path);
    const bool here = wt_is_this(s, w), usable = !w->prunable && !w->bare;
    menu_title(path);
    if (ImGui::MenuItem("Open", nullptr, false, usable && !here)) worktree_open_path(path);
    ImGui::Separator();
    if (ImGui::MenuItem("Show in Explorer", nullptr, false, usable)) app_show_in_explorer(path);
    if (ImGui::MenuItem("Open in terminal", nullptr, false, usable)) app_open_shell(path);
    if (ImGui::MenuItem("Open in editor", nullptr, false, usable)) app_open_in_editor(path);
    if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(path);
    if (!w->is_main) {
        ImGui::Separator();
        if (w->locked) {
            if (ImGui::MenuItem("Unlock")) worktree_run(NAV_WT_UNLOCK, path);
        } else if (ImGui::MenuItem("Lock", nullptr, false, !w->prunable)) {
            worktree_run(NAV_WT_LOCK, path);
        }
        if (!w->locked && ImGui::IsItemHovered()) theme_tooltip("A locked worktree is never pruned or removed (also for a folder on a removable drive).");
        if (ImGui::MenuItem("Remove...", nullptr, false, !here && !w->locked && !w->prunable)) worktree_remove_open(path);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && (here || w->locked))
            theme_tooltip("%s", here ? "This is the open worktree: open another one to remove it." : "Unlock it first.");
    }
    bool any_missing = false;
    for (u32 i = 0; i < s->worktrees.items.count; ++i) any_missing |= s->worktrees.items.data[i].prunable;
    if (any_missing) {
        ImGui::Separator();
        if (ImGui::MenuItem("Forget missing worktrees (prune)")) worktree_run(NAV_WT_PRUNE, nullptr);
    }
}

static void wt_add() { worktree_new_open(nullptr); }

// ---- the pane ---------------------------------------------------------------------------------------------------------------

static NavSectionDesc s_sections[NAV_SECTION_COUNT] = {
    { "REPOSITORIES", 0, repo_item, repo_open, repo_open, repo_menu, "Add a repository", repo_add, repo_add_popup, false, -1,
      "None yet: + clones, creates or adds one" },
    { "BRANCHES", 0, branch_item, nullptr, branch_activate, branch_menu, "New branch", branch_add, nullptr, false, -1 },
    { "REMOTES", 0, remote_item, nullptr, remote_activate, remote_menu, "Edit remotes", remote_add, nullptr, false, -1 },
    { "TAGS", 0, tag_item, nullptr, nullptr, tag_menu, nullptr, nullptr, nullptr, false, -1 },
    { "STASHES", 0, stash_item, stash_show, stash_show, stash_menu, "Stash all changes", stash_add, nullptr, false, -1 },
    { "WORKTREES", 0, wt_item, nullptr, wt_activate, wt_menu, "New worktree", wt_add, nullptr, false, -1 },
};

void nav_real() {
    repos_build();
    const RepoSnap* s = snap();
    s_locals.count = 0;
    for (u32 i = 0; s && i < s->refs.branches.count; ++i)
        if (!s->refs.branches.data[i].remote_branch) vec_push(&s_locals, i);
    remotes_build(s);
    s_sections[NAV_REPOS].count = g_settings.repo_count;
    s_sections[NAV_BRANCHES].count = s_locals.count;
    s_sections[NAV_REMOTES].count = s_remote_rows.count;
    s_sections[NAV_TAGS].count = s ? s->tags.tags.count : 0;
    s_sections[NAV_STASHES].count = s ? s->stashes.entries.count : 0;
    s_sections[NAV_STASHES].selected = nav_stash_shown();
    s_sections[NAV_WORKTREES].count = s ? s->worktrees.items.count : 0;
    nav_draw("##nav", s_sections, s ? NAV_SECTION_COUNT : 1);
}

// Ctrl+T / Ctrl+B.
void cmd_show_repo_list() { nav_focus(NAV_REPOS); }
void cmd_show_branch_list() {
    if (snap()) nav_focus(NAV_BRANCHES);
}
