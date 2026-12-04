// Toolbar: the current repository picker (grouped by GitHub owner), the current branch picker, and the sync button
// (publish repository / publish branch / pull / push / fetch, force push, progress + cancel, auto fetch).
#include "app/app.h"
#include "app/filter_list.h"
#include "app/hotkeys.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include "core/timer.h"
#include "gh/gh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// ---- helpers -------------------------------------------------------------------------------------------------------

void tbui_net_for_url(const char* url, TbNet* out) {
    *out = {};
    if (url && url[0]) repo_cred_for_url(url, out->cred_host, sizeof(out->cred_host), out->cred_helper, sizeof(out->cred_helper));
}

const char* tbui_main_remote(const RepoSnap* s) {
    if (!s || !s->remotes.remotes.count) return "";
    const char* up = repo_upstream_remote(s);
    if (up[0]) return up;
    if (git_remotes_find(&s->remotes, "origin") != ~0u) return "origin";
    return git_remotes_str(&s->remotes, s->remotes.remotes.data[0].name);
}

void tbui_show_failure(const char* title, u8 fail, const char* message, const char* url, const char* command) {
    GhRemoteUrl u;
    if (fail == GF_AUTH && g_gh.ok && url && gh_remote_url_parse(url, &u) && gh_url_is_https(&u)) {
        github_auth_failed(u.host, message);
        return;
    }
    ui_error_show(title, message, command);
}

static i64 unix_now() { return (i64)_time64(nullptr); }

// ---- repository picker ----------------------------------------------------------------------------------------------

namespace {
struct TbRepoMeta {
    char path[1024];
    char owner[128];
};
struct TbMetaReq {
    u32 count;
    char paths[REPOS_MAX][1024];
    char urls[REPOS_MAX][512];
};
}  // namespace

static TbRepoMeta s_meta[REPOS_MAX];
static u32 s_meta_count;
static bool s_meta_dirty = true, s_meta_loading;
static FilterListState s_repo_list, s_branch_list;
static bool s_open_repo_list, s_open_branch_list;
static u32 s_repo_order[REPOS_MAX];
static u8 s_repo_section[REPOS_MAX];
static const char* s_repo_sections[64];
static char s_repo_names[REPOS_MAX][160];

void toolbar_repo_meta_reload() { s_meta_dirty = true; }

static bool owner_of_url(const char* url, char* owner, u32 cap) {
    GhRemoteUrl u;
    owner[0] = 0;
    if (!url || !gh_remote_url_parse(url, &u)) return false;
    const GhAuthStatus* auth = repo_gh_auth();
    const bool gh = !_stricmp(u.host, "github.com") || (auth && gh_auth_knows_host(auth, u.host));
    if (gh) snprintf(owner, cap, "%s", u.owner);
    return gh;
}

static void meta_work(TaskCtx* t) {
    TbMetaReq* r = (TbMetaReq*)t->user;
    tb_read_origin_urls(r->paths, r->count, r->urls, &t->cancel);
    t->ok = true;
}

static void meta_done(TaskCtx* t) {
    TbMetaReq* r = (TbMetaReq*)t->user;
    s_meta_loading = false;
    if (t->ok) {
        s_meta_count = r->count;
        for (u32 i = 0; i < r->count; ++i) {
            snprintf(s_meta[i].path, sizeof(s_meta[i].path), "%s", r->paths[i]);
            owner_of_url(r->urls[i], s_meta[i].owner, sizeof(s_meta[i].owner));
        }
    }
    free(r);
}

static void meta_load() {
    if (s_meta_loading || !g_git.ok) return;
    TbMetaReq* r = (TbMetaReq*)calloc(1, sizeof(TbMetaReq));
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

static const char* repo_owner(u32 i) {
    const RepoEntry& e = g_settings.repos[i];
    if ((i32)i == g_settings.selected_repo && repo_snap()) {       // live: follows origin changes right away
        static char live[128];
        return owner_of_url(repo_remote_url(repo_snap(), "origin"), live, sizeof(live)) ? live : "";
    }
    for (u32 k = 0; k < s_meta_count; ++k)
        if (!_stricmp(s_meta[k].path, e.path)) return s_meta[k].owner;
    return "";
}

static u32 s_repo_sec_count;

static void repo_rows_build() {
    if (s_meta_dirty || s_meta_count != g_settings.repo_count) meta_load();
    static TbRepoKey keys[REPOS_MAX];
    const u32 n = g_settings.repo_count;
    for (u32 i = 0; i < n; ++i) {
        tb_path_leaf(g_settings.repos[i].path, s_repo_names[i], sizeof(s_repo_names[i]));      // folder name
        keys[i] = { repo_owner(i), g_settings.repos[i].alias[0] ? g_settings.repos[i].alias : s_repo_names[i] };
    }
    s_repo_sec_count = tb_repo_order(keys, n, s_repo_order, s_repo_section, s_repo_sections, ARRAY_COUNT(s_repo_sections));
}

static void repo_item(void*, u32 row, FilterListItem* out) {
    const u32 i = s_repo_order[row];
    const RepoEntry& r = g_settings.repos[i];
    out->label = r.alias[0] ? r.alias : s_repo_names[i];
    out->detail = r.alias[0] ? s_repo_names[i] : nullptr;
    out->section = s_repo_section[row];
    out->icon = ICON_REPO;
    out->current = (i32)i == g_settings.selected_repo;
}

static void repo_menu(void*, u32 row) {
    const u32 i = s_repo_order[row];
    const RepoEntry& r = g_settings.repos[i];
    ImGui::TextDisabled("%s", r.path);
    ImGui::Separator();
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
    ImGui::Separator();
    if (ImGui::MenuItem("Remove...")) {
        ImGui::CloseCurrentPopup();
        remove_dialog_open(i);
    }
}

// A compact "label v" button at the cursor (right of a picker's filter). True when pressed.
static bool picker_button(const char* label, bool chevron) {
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 cw = chevron ? ui_px(16) : 0.0f;
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const ImVec2 size(floorf(ts.x + ui_px(24) + cw), ImGui::GetFrameHeight());
    const ImVec2 a = ImGui::GetCursorScreenPos();
    theme_primary_push();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui_px(12), ImGui::GetStyle().FramePadding.y));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleVar(2);
    const ImU32 icon_col = ui_col(theme_primary_text());
    theme_primary_pop();
    ImGui::PopFont();
    if (chevron) ui_icon(ImGui::GetWindowDrawList(), ICON_CHEVRON_DOWN, ImVec2(floorf(a.x + size.x - ui_px(14)), floorf(a.y + size.y * 0.5f)), ui_px(10),
                         icon_col);
    return pressed;
}

static f32 picker_button_width(const char* label, bool chevron) {
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 w = floorf(ImGui::CalcTextSize(label).x + ui_px(24) + (chevron ? ui_px(16) : 0.0f));
    ImGui::PopFont();
    return w;
}

void toolbar_repo_button(ImVec2 size) {
    const char* name = app_repo_name();
    const bool open = ImGui::IsPopupOpen("##repo_picker");
    UiToolbarButton b = { "repo", "Current repository", name ? name : "No repository", ICON_REPO, true, open, false, -1.0f };
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if (ui_toolbar_button(&b, size) || s_open_repo_list) {
        s_open_repo_list = false;
        filter_list_reset(&s_repo_list);
        ImGui::OpenPopup("##repo_picker");
    }
    if (!filter_list_begin_popup("##repo_picker", ImVec2(a.x, a.y + size.y))) return;
    repo_rows_build();
    const f32 w = ui_px(400), gap = ui_px(8), bw = picker_button_width("Add", true);
    const ImVec2 fa = ImGui::GetCursorScreenPos();
    FilterListDesc d = { g_settings.repo_count, repo_item, nullptr, s_repo_sections, s_repo_sec_count, "Filter repositories",
                         "No repositories yet: add, create or clone one.", 0.0f };
    d.menu = repo_menu;
    d.filter_width = w - bw - gap;
    const i32 pick = filter_list_draw("##repos", &s_repo_list, &d, w);
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(fa.x + w - bw, fa.y));
    if (picker_button("Add", true)) ImGui::OpenPopup("##repo_add_menu");
    ImGui::SetCursorScreenPos(after);
    if (ImGui::BeginPopup("##repo_add_menu")) {
        char k[32];
        if (ImGui::MenuItem("Clone repository...", cmd_keys(CMD_CLONE_REPO, k, sizeof(k)))) { ImGui::CloseCurrentPopup(); clone_dialog_open(CLONE_TAB_GITHUB, nullptr); }
        if (ImGui::MenuItem("Create new repository...", cmd_keys(CMD_NEW_REPO, k, sizeof(k)))) { ImGui::CloseCurrentPopup(); create_dialog_open(nullptr, nullptr); }
        if (ImGui::MenuItem("Add existing repository...", cmd_keys(CMD_ADD_REPO, k, sizeof(k)))) { ImGui::CloseCurrentPopup(); add_dialog_open(nullptr); }
        ImGui::EndPopup();
    }
    if (pick >= 0) {
        g_settings.selected_repo = (i32)s_repo_order[pick];
        settings_dirty();
        ImGui::CloseCurrentPopup();
    }
    filter_list_end_popup();
}

// ---- branch picker ----------------------------------------------------------------------------------------------------

enum TbBranchSection : u8 { TBSEC_DEFAULT, TBSEC_RECENT, TBSEC_OTHER, TBSEC_REMOTE };

namespace {
struct TbBranchRow {
    u32 branch;         // index into refs.branches
    u8 section;
};
}  // namespace
static TbBranchRow s_branch_rows[4096];
static u32 s_branch_count;

// A remote branch with no local branch of the same name tracking it (HEAD symrefs are already excluded).
static bool remote_only(const RepoSnap* s, const GitBranch& b) {
    if (!b.remote_branch) return false;
    const char* full = git_refs_str(&s->refs, b.name);     // "origin/x"
    for (u32 i = 0; i < s->refs.branches.count; ++i) {
        const GitBranch& l = s->refs.branches.data[i];
        if (!l.remote_branch && !strcmp(git_refs_str(&s->refs, l.upstream_name), full)) return false;
    }
    const char* slash = strchr(full, '/');
    return !slash || git_refs_find(&s->refs, slash + 1, false) == ~0u;
}

static void branch_rows_build(const RepoSnap* s) {
    s_branch_count = 0;
    const char* def = s->default_branch;
    auto push = [&](u32 i, u8 sec) {
        if (s_branch_count < ARRAY_COUNT(s_branch_rows)) s_branch_rows[s_branch_count++] = { i, sec };
    };
    const u32 di = def[0] ? git_refs_find(&s->refs, def, false) : ~0u;
    if (di != ~0u) push(di, TBSEC_DEFAULT);
    bool recent[4096] = {};
    for (u32 k = 0; k < s->recent.items.count; ++k) {
        const u32 i = git_refs_find(&s->refs, git_str_list_get(&s->recent, k), false);
        if (i == ~0u || i == di || i >= ARRAY_COUNT(recent)) continue;
        recent[i] = true;
        push(i, TBSEC_RECENT);
    }
    for (u32 i = 0; i < s->refs.branches.count; ++i) {
        const GitBranch& b = s->refs.branches.data[i];
        if (!b.remote_branch && i != di && !(i < ARRAY_COUNT(recent) && recent[i])) push(i, TBSEC_OTHER);
    }
    for (u32 i = 0; i < s->refs.branches.count; ++i)
        if (remote_only(s, s->refs.branches.data[i])) push(i, TBSEC_REMOTE);
}

static void branch_item(void*, u32 row, FilterListItem* out) {
    const RepoSnap* s = repo_snap();
    const GitBranch& b = s->refs.branches.data[s_branch_rows[row].branch];
    static char ago[64];
    out->label = git_refs_str(&s->refs, b.name);
    out->detail = ui_time_ago(b.committer_time, ago, sizeof(ago));
    out->section = s_branch_rows[row].section;
    out->icon = ICON_BRANCH;
    out->current = b.is_head;
}

static void branch_menu(void*, u32 row) {
    const RepoSnap* s = repo_snap();
    if (!s || s_branch_rows[row].branch >= s->refs.branches.count) return;
    const GitBranch& b = s->refs.branches.data[s_branch_rows[row].branch];
    const char* name = git_refs_str(&s->refs, b.name);
    const char* cur = repo_branch_name(s);
    const bool remote = b.remote_branch;
    ImGui::TextDisabled("%s", name);
    ImGui::Separator();
    if (!b.is_head && ImGui::MenuItem("Switch to this branch")) { ImGui::CloseCurrentPopup(); branch_switch(name, remote); }
    if (!remote && ImGui::MenuItem("Rename...")) { ImGui::CloseCurrentPopup(); branch_rename_open(name); }
    if (!remote && ImGui::MenuItem("Delete...")) { ImGui::CloseCurrentPopup(); branch_delete_open(name); }
    if (ImGui::MenuItem("New branch from here...")) { ImGui::CloseCurrentPopup(); branch_new_open(name); }
    if (!b.is_head && cur[0]) {
        ImGui::Separator();
        char label[400], esc[300];
        ui_label_esc(cur, esc, sizeof(esc));
        snprintf(label, sizeof(label), "Merge into %s...", esc);
        if (ImGui::MenuItem(label)) { ImGui::CloseCurrentPopup(); branch_merge_open(TBB_MERGE, name); }
        snprintf(label, sizeof(label), "Squash and merge into %s...", esc);
        if (ImGui::MenuItem(label)) { ImGui::CloseCurrentPopup(); branch_merge_open(TBB_SQUASH, name); }
        snprintf(label, sizeof(label), "Rebase %s onto this...", esc);
        if (ImGui::MenuItem(label)) { ImGui::CloseCurrentPopup(); branch_merge_open(TBB_REBASE, name); }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Copy branch name")) ImGui::SetClipboardText(name);
}

void toolbar_branch_button(ImVec2 size) {
    const RepoSnap* s = repo_snap();
    char value[300], sha[16];
    const char* title = "Current branch";
    if (!s) {
        snprintf(value, sizeof(value), "%s", app_has_repo() ? "..." : "-");
    } else if (s->status.detached) {
        title = "Detached HEAD";
        snprintf(value, sizeof(value), "%s", repo_head_short(s, sha, sizeof(sha)));
    } else {
        snprintf(value, sizeof(value), "%s%s", repo_branch_name(s), s->status.initial ? " (no commits)" : "");
    }
    if (s && s->state.op == GIT_OP_REBASE) title = "Rebasing";
    const bool open = ImGui::IsPopupOpen("##branch_picker");
    UiToolbarButton b = { "branch", title, value, ICON_BRANCH, true, open, !s, -1.0f };
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if ((ui_toolbar_button(&b, size) || s_open_branch_list) && s) {
        s_open_branch_list = false;
        filter_list_reset(&s_branch_list);
        ImGui::OpenPopup("##branch_picker");
    }
    if (!s || !filter_list_begin_popup("##branch_picker", ImVec2(a.x, a.y + size.y))) return;
    branch_rows_build(s);
    static const char* const sections[] = { "Default branch", "Recent branches", "Other branches", "Remote branches" };
    const f32 w = ui_px(420), gap = ui_px(8), bw = picker_button_width("New branch", false);
    const ImVec2 fa = ImGui::GetCursorScreenPos();
    FilterListDesc d = { s_branch_count, branch_item, nullptr, sections, 4, "Filter branches", "No branches match.", 0.0f };
    d.menu = branch_menu;
    d.filter_width = w - bw - gap;
    const i32 pick = filter_list_draw("##branches", &s_branch_list, &d, w);
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(fa.x + w - bw, fa.y));
    if (picker_button("New branch", false)) {
        ImGui::CloseCurrentPopup();
        branch_new_open(nullptr);
    }
    ImGui::SetCursorScreenPos(after);
    // Footer: Desktop's "Choose a branch to merge into <current>".
    const char* cur = repo_branch_name(s);
    if (cur[0] && !s->status.initial) {
        char label[400], esc[300];
        snprintf(label, sizeof(label), "Choose a branch to merge into %s", ui_label_esc(cur, esc, sizeof(esc)));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
        if (ImGui::Button(label, ImVec2(w, ImGui::GetFrameHeight() + ui_px(6)))) {
            ImGui::CloseCurrentPopup();
            branch_merge_open(TBB_MERGE, nullptr);
        }
        ImGui::PopStyleVar();
    }
    if (pick >= 0 && (u32)pick < s_branch_count) {
        const GitBranch& br = s->refs.branches.data[s_branch_rows[pick].branch];
        ImGui::CloseCurrentPopup();
        if (!br.is_head) branch_switch(git_refs_str(&s->refs, br.name), br.remote_branch);
    }
    filter_list_end_popup();
}

// ---- sync ---------------------------------------------------------------------------------------------------------------

namespace {
struct TbSyncTask {
    TbSyncReq req;
    bool silent;                // auto fetch: errors stay quiet (auth once)
    char url[2048];             // the remote's URL (sign-in suggestion)
    char command[512];          // "git push origin main" for the error dialog
};
}  // namespace

// One running sync per repository: a sync of one repository never blocks another one's button.
namespace {
struct TbSyncSlot {
    u32 task;                           // 0 = free
    u8 op;
    char repo[1024];
};
}  // namespace
static TbSyncSlot s_syncs[8];
static u8 s_dev_op;                     // --open sync-progress

static TbSyncSlot* sync_slot(const char* repo) {
    if (!repo) return nullptr;
    for (TbSyncSlot& sl : s_syncs)
        if (sl.task && !_stricmp(sl.repo, repo)) return &sl;
    return nullptr;
}
static f64 s_auto_attempt_unix;         // last auto fetch start (unix seconds)
static char s_auto_repo[1024];
static bool s_auth_hint_shown;
static bool s_diverged_open, s_rejected_open, s_force_open, s_force_dont_ask;
static u8 s_rejected_kind;
static char s_rejected_msg[1024];
// Dev: --open sync-progress draws the busy state with fixed values; sync-menu opens the force push dropdown.
static bool s_dev_progress, s_dev_menu;

bool sync_busy() { return sync_slot(repo_path()) != nullptr || s_dev_progress; }

static void sync_work(TaskCtx* t) {
    TbSyncTask* r = (TbSyncTask*)t->user;
    GitOpResult* res = (GitOpResult*)calloc(1, sizeof(GitOpResult));
    t->payload = res;
    GitOpResult tmp;
    t->ok = tb_sync_run(&r->req, &t->cancel, task_progress_fn, t, res ? res : &tmp, &t->err);
}

static void sync_done(TaskCtx* t) {
    TbSyncTask* r = (TbSyncTask*)t->user;
    GitOpResult* res = (GitOpResult*)t->payload;
    for (TbSyncSlot& sl : s_syncs)
        if (sl.task == t->id) sl.task = 0;
    const u8 fail = res ? res->fail : (u8)GF_ERROR;
    const bool current = repo_path() && !_stricmp(repo_path(), r->req.repo);
    if (!t->ok && !task_was_cancelled(t) && fail != GF_CANCELLED) {
        if (r->silent) {
            if (fail == GF_AUTH && !s_auth_hint_shown) {
                s_auth_hint_shown = true;
                tbui_show_failure("Fetch failed", fail, t->err.msg, r->url, r->command);
            }
        } else if (fail == GF_DIVERGED && current) {
            s_diverged_open = true;
        } else if ((fail == GF_REJECTED || fail == GF_STALE_LEASE) && current) {
            s_rejected_kind = fail;
            snprintf(s_rejected_msg, sizeof(s_rejected_msg), "%s", t->err.msg);
            s_rejected_open = true;
        } else {
            static const char* const titles[] = { "Fetch failed", "Pull failed", "Push failed", "Publishing the branch failed", "Force push failed" };
            tbui_show_failure(r->req.op < ARRAY_COUNT(titles) ? titles[r->req.op] : "Failed", fail, t->err.msg, r->url, r->command);
        }
    } else if (t->ok && res && res->outcome == GO_CONFLICTS) {
        g_app.tab = TAB_CHANGES;        // the conflicts view takes over
    }
    free(res);
    free(r);
}

static bool sync_start_ex(u8 op, u8 pull_mode, bool silent) {
    const RepoSnap* s = repo_snap();
    const char* path = repo_path();
    if (!s || !path || sync_slot(path)) return false;
    TbSyncSlot* slot = nullptr;
    for (TbSyncSlot& sl : s_syncs)
        if (!sl.task) { slot = &sl; break; }
    if (!slot) return false;
    TbSyncTask* r = (TbSyncTask*)calloc(1, sizeof(TbSyncTask));
    if (!r) return false;
    TbSyncReq* q = &r->req;
    snprintf(q->repo, sizeof(q->repo), "%s", path);
    q->op = op;
    q->pull_mode = pull_mode;
    const char* remote = op == TBO_PUBLISH_BRANCH ? (git_remotes_find(&s->remotes, "origin") != ~0u ? "origin" : tbui_main_remote(s))
                                                  : tbui_main_remote(s);
    snprintf(q->remote, sizeof(q->remote), "%s", remote);
    snprintf(q->branch, sizeof(q->branch), "%s", repo_branch_name(s));
    if (op == TBO_PUSH || op == TBO_FORCE_PUSH) snprintf(q->remote_branch, sizeof(q->remote_branch), "%s", repo_upstream_branch(s));
    if (op == TBO_FORCE_PUSH) snprintf(q->lease_sha, sizeof(q->lease_sha), "%s", repo_upstream_sha(s));
    q->fetch_upstream_too = op == TBO_FETCH;
    snprintf(r->url, sizeof(r->url), "%s", repo_remote_url(s, remote));
    tbui_net_for_url(r->url, &q->net);
    r->silent = silent;
    static const char* const verbs[] = { "fetch", "pull", "push", "push --set-upstream", "push --force-with-lease" };
    snprintf(r->command, sizeof(r->command), "git %s %s%s%s", verbs[op < 5 ? op : 0], remote, op >= TBO_PUSH ? " " : "", op >= TBO_PUSH ? q->branch : "");
    static const char* const labels[] = { "Fetching", "Pulling from", "Pushing to", "Publishing to", "Force pushing to" };
    char label[96];
    snprintf(label, sizeof(label), "%s %s", labels[op < 5 ? op : 0], remote);
    const TaskDesc d = { label, path, TASK_WRITE, sync_work, sync_done, r };
    const u32 id = task_start(&d);
    if (!id) {
        free(r);
        return false;
    }
    slot->task = id;
    slot->op = op;
    snprintf(slot->repo, sizeof(slot->repo), "%s", path);
    return true;
}

void sync_start(u8 op, u8 pull_mode) { sync_start_ex(op, pull_mode, false); }

static TbSync sync_state(const RepoSnap* s) {
    if (!s) return {};
    TbSyncInput in = {};
    in.remote_count = s->remotes.remotes.count;
    const GitBranch* hb = repo_head_branch(s);
    in.has_upstream = s->status.upstream != 0;
    in.upstream_gone = hb && hb->upstream_gone;
    in.detached = s->status.detached;
    in.initial = s->status.initial;
    in.has_ab = s->status.has_ab;
    in.ahead = s->status.ahead;
    in.behind = s->status.behind;
    return tb_sync_state(&in);
}

// Background fetch every auto_fetch_minutes for the selected repository (silent; FETCH_HEAD tells when we last did).
static void auto_fetch(const RepoSnap* s) {
    if (!s || !g_settings.auto_fetch_minutes || !s->remotes.remotes.count || repo_state() != REPO_READY) return;
    const char* path = repo_path();
    if (sync_slot(path)) {                     // a sync of this repository runs: look again later
        repo_wake_at(timer_now() + 30.0);
        return;
    }
    if (_stricmp(s_auto_repo, path)) {         // another repository: its own schedule
        snprintf(s_auto_repo, sizeof(s_auto_repo), "%s", path);
        s_auto_attempt_unix = 0;
    }
    const f64 interval = g_settings.auto_fetch_minutes * 60.0;
    const f64 last = fmax((f64)s->last_fetched, s_auto_attempt_unix);
    const f64 now = (f64)unix_now();
    if (now - last >= interval) {
        s_auto_attempt_unix = now;
        sync_start_ex(TBO_FETCH, GPULL_CONFIG, true);
        repo_wake_at(timer_now() + interval);
    } else {
        repo_wake_at(timer_now() + (interval - (now - last)) + 1.0);
    }
}

void toolbar_sync_button(ImVec2 size) {
    const RepoSnap* s = repo_snap();
    auto_fetch(s);
    const TbSync st = sync_state(s);
    char title[160], value[300], ago[64];
    u8 icon = ICON_SYNC;
    const char* remote = tbui_main_remote(s);
    snprintf(title, sizeof(title), "Last fetched %s", s ? ui_time_ago(s->last_fetched, ago, sizeof(ago)) : "never");
    switch (st.kind) {
        case TBS_NONE: snprintf(value, sizeof(value), "Fetch origin"); break;
        case TBS_PUBLISH_REPO:
            icon = ICON_PUBLISH;
            snprintf(title, sizeof(title), "Publish this repository to GitHub");
            snprintf(value, sizeof(value), "Publish repository");
            break;
        case TBS_PUBLISH_BRANCH:
            icon = ICON_PUBLISH;
            snprintf(title, sizeof(title), "Publish this branch to %s", git_remotes_find(&s->remotes, "origin") != ~0u ? "origin" : remote);
            snprintf(value, sizeof(value), "Publish branch");
            break;
        case TBS_PULL:
            icon = ICON_PULL;
            if (st.diverged) snprintf(value, sizeof(value), "Pull %s  \xE2\x86\x93%u \xE2\x86\x91%u", remote, s->status.behind, s->status.ahead);
            else snprintf(value, sizeof(value), "Pull %s  \xE2\x86\x93%u", remote, s->status.behind);
            break;
        case TBS_PUSH:
            icon = ICON_PUSH;
            snprintf(value, sizeof(value), "Push %s  \xE2\x86\x91%u", remote, s->status.ahead);
            break;
        default: snprintf(value, sizeof(value), "Fetch %s", remote[0] ? remote : "origin"); break;
    }
    // Running: the label + git's progress line, a bar along the bottom, a cancel x at the right.
    TaskInfo info = {};
    const TbSyncSlot* slot = sync_slot(repo_path());       // this repository's sync (others don't show here)
    const bool busy = s_dev_progress || (slot && task_info(slot->task, &info));
    const u8 busy_op = s_dev_progress ? s_dev_op : slot ? slot->op : (u8)TBO_FETCH;
    f32 progress = -1.0f;
    if (busy) {
        if (s_dev_progress) {
            snprintf(info.label, sizeof(info.label), "Pushing to origin");
            snprintf(info.text, sizeof(info.text), "Writing objects 42%% (420/1000)");
            info.fraction = 0.42f;
        }
        snprintf(title, sizeof(title), "%s", info.label);
        snprintf(value, sizeof(value), "%s", info.text[0] ? info.text : "Working...");
        progress = info.fraction >= 0.0f ? info.fraction : (f32)fmod(ImGui::GetTime() * 0.5, 1.0);
        icon = busy_op == TBO_PULL ? ICON_PULL : busy_op == TBO_FETCH ? ICON_SYNC : ICON_PUSH;
    }
    const bool menu = !busy && st.diverged;
    const f32 side = (busy || menu) ? ui_px(36) : 0.0f;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    UiToolbarButton b = { "sync", title, value, icon, false, ImGui::IsPopupOpen("##sync_menu"), !s, progress };
    if (ui_toolbar_button(&b, ImVec2(size.x - side, size.y)) && !busy) {
        switch (st.kind) {
            case TBS_PUBLISH_REPO: publish_dialog_open(); break;
            case TBS_PUBLISH_BRANCH: sync_start(TBO_PUBLISH_BRANCH, 0); break;
            case TBS_PULL: sync_start(TBO_PULL, GPULL_CONFIG); break;
            case TBS_PUSH: sync_start(TBO_PUSH, 0); break;
            default: sync_start(TBO_FETCH, 0); break;
        }
    }
    if (busy && progress >= 0.0f) {       // the bar continues under the side part
        const f32 h = ui_px(3);
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x + size.x - side, a.y + size.y - h), ImVec2(a.x + size.x, a.y + size.y),
                                                  ui_col(g_pal.container_highest));
    }
    if (!side) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(a.x + size.x - side, a.y);
    ImGui::SetCursorScreenPos(p);
    const bool pressed = ImGui::InvisibleButton("##sync_side", ImVec2(side, size.y));
    const bool hov = ImGui::IsItemHovered();
    if (hov) dl->AddRectFilled(p, ImVec2(p.x + side, p.y + size.y - (busy ? ui_px(3) : 0.0f)), ui_col(theme_mix(g_pal.page, g_pal.on_surface, 0.06f)));
    dl->AddRectFilled(ImVec2(p.x, p.y + ui_px(12)), ImVec2(p.x + 1.0f, p.y + size.y - ui_px(12)), ImGui::GetColorU32(ImGuiCol_Border));
    const ImVec2 c(floorf(p.x + side * 0.5f), floorf(p.y + size.y * 0.5f));
    if (busy) {
        ui_icon(dl, ICON_X, c, ui_px(12), ui_col(hov ? g_pal.on_surface : g_pal.on_surface_variant));
        if (hov) ImGui::SetTooltip("Cancel");
        if (pressed) {
            if (s_dev_progress) s_dev_progress = false;
            else if (slot) task_cancel(slot->task);
        }
        return;
    }
    ui_icon(dl, ICON_CHEVRON_DOWN, c, ui_px(12), ui_col(g_pal.on_surface_variant));
    if (pressed || s_dev_menu) ImGui::OpenPopup("##sync_menu");
    s_dev_menu = false;
    ImGui::SetNextWindowPos(ImVec2(a.x, a.y + size.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(10), ui_px(10)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(8), ui_px(6)));
    if (ImGui::BeginPopup("##sync_menu")) {
        char label[300], esc[200];
        snprintf(label, sizeof(label), "Force push %s", ui_label_esc(remote, esc, sizeof(esc)));
        ImGui::PushFont(g_fonts.medium, 0.0f);
        const bool force = ImGui::Selectable(label, false, 0, ImVec2(size.x - ui_px(20), 0.0f));
        ImGui::PopFont();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x - ui_px(20));
        ImGui::TextColored(g_pal.on_surface_variant, "Overwrite any changes on %s with your local branch. Use it after rebasing or amending "
                                                     "commits you had already pushed.", remote);
        ImGui::PopTextWrapPos();
        if (force) {
            ImGui::CloseCurrentPopup();
            if (g_settings.confirm_force_push) {
                s_force_dont_ask = false;
                s_force_open = true;
            } else {
                sync_start(TBO_FORCE_PUSH, 0);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

// ---- sync dialogs -------------------------------------------------------------------------------------------------------

void toolbar_dialogs() {
    const RepoSnap* s = repo_snap();
    const char* branch = s ? repo_branch_name(s) : "";
    const char* remote = tbui_main_remote(s);
    if (ui_modal_begin("##diverged", "Your branch and the remote have diverged", &s_diverged_open, ui_px(520))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::Text("%s and %s/%s both have commits the other doesn't have (%u to pull, %u to push).", branch, remote,
                    s ? repo_upstream_branch(s) : "", s ? s->status.behind : 0, s ? s->status.ahead : 0);
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_form_hint("Merge creates a merge commit joining both histories. Rebase replays your commits on top of the remote "
                     "ones (a straight history; your commits get new ids).");
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel", "Rebase", "Merge" };
        const i32 r = ui_modal_buttons(buttons, 3, 2, 0);
        if (r == 1) sync_start(TBO_PULL, GPULL_REBASE);
        if (r == 2) sync_start(TBO_PULL, GPULL_MERGE);
        ui_modal_end();
    }
    const bool stale = s_rejected_kind == GF_STALE_LEASE;
    if (ui_modal_begin("##rejected", stale ? "The remote branch changed" : "Push rejected", &s_rejected_open, ui_px(560))) {
        ImGui::PushTextWrapPos(0.0f);
        if (stale)
            ImGui::Text("%s/%s moved since you last fetched, so the force push was stopped to keep those commits. Fetch, look at "
                        "what changed, then decide again.", remote, s ? repo_upstream_branch(s) : "");
        else
            ImGui::Text("%s has commits that aren't on your branch yet. Pull them first (merge or rebase), then push again.", remote);
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ImGui::PushFont(g_fonts.mono, theme_font_size(0.9333f));
        ImGui::PushStyleColor(ImGuiCol_Text, g_pal.on_surface_variant);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(s_rejected_msg);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::PopFont();
        static const char* const buttons_pull[] = { "Close", "Fetch", "Pull" };
        static const char* const buttons_stale[] = { "Close", "Fetch" };
        const i32 r = stale ? ui_modal_buttons(buttons_stale, 2, 1, 0) : ui_modal_buttons(buttons_pull, 3, 2, 0);
        if (r == 1) sync_start(TBO_FETCH, 0);
        if (r == 2) sync_start(TBO_PULL, GPULL_CONFIG);
        ui_modal_end();
    }
    if (ui_modal_begin("##force", "Force push?", &s_force_open, ui_px(500))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::Text("Are you sure you want to force push %s to %s/%s?", branch, remote, s ? repo_upstream_branch(s) : "");
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_form_hint("This overwrites the remote branch with yours: commits that are only on the remote are lost for everyone. "
                     "The push stops if the remote changed since your last fetch.");
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ImGui::Checkbox("Do not ask again", &s_force_dont_ask);
        static const char* const buttons[] = { "Cancel", "Force push" };
        if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) {
            if (s_force_dont_ask) {
                g_settings.confirm_force_push = false;
                settings_dirty();
            }
            sync_start(TBO_FORCE_PUSH, 0);
        }
        ui_modal_end();
    }
}

// ---- commands -----------------------------------------------------------------------------------------------------------

void cmd_show_repo_list() { s_open_repo_list = true; }
void cmd_show_branch_list() { s_open_branch_list = true; }

void cmd_push() {
    const RepoSnap* s = repo_snap();
    const TbSync st = sync_state(s);
    if (st.kind == TBS_PUBLISH_REPO) publish_dialog_open();
    else if (st.kind == TBS_PUBLISH_BRANCH) sync_start(TBO_PUBLISH_BRANCH, 0);
    else if (s && !s->status.detached && !s->status.initial) sync_start(TBO_PUSH, 0);
}

void cmd_pull() {
    const TbSync st = sync_state(repo_snap());
    if (st.kind == TBS_PULL || st.kind == TBS_PUSH || st.kind == TBS_FETCH) sync_start(TBO_PULL, GPULL_CONFIG);
}

void cmd_fetch() {
    const RepoSnap* s = repo_snap();
    if (s && s->remotes.remotes.count) sync_start(TBO_FETCH, 0);
}

bool toolbar_dev_open(const char* name) {
    if (!strcmp(name, "repo-list")) s_open_repo_list = true;
    else if (!strcmp(name, "branch-list")) s_open_branch_list = true;
    else if (!strcmp(name, "sync-progress")) s_dev_progress = true, s_dev_op = TBO_PUSH;
    else if (!strcmp(name, "diverged")) s_diverged_open = true;
    else if (!strcmp(name, "rejected")) {
        s_rejected_kind = GF_REJECTED;
        snprintf(s_rejected_msg, sizeof(s_rejected_msg), "! [rejected] main -> main (fetch first)\nerror: failed to push some refs");
        s_rejected_open = true;
    } else if (!strcmp(name, "force-push")) s_force_open = true;
    else if (!strcmp(name, "sync-menu")) s_dev_menu = true;
    // Live runs through the real task wiring (local fixtures only): the shot shows the state afterwards.
    else if (!strcmp(name, "run-fetch")) sync_start(TBO_FETCH, 0);
    else if (!strcmp(name, "run-pull")) sync_start(TBO_PULL, GPULL_CONFIG);
    else if (!strcmp(name, "run-push")) sync_start(TBO_PUSH, 0);
    else if (!strcmp(name, "run-publish-branch")) sync_start(TBO_PUBLISH_BRANCH, 0);
    else return false;
    return true;
}
