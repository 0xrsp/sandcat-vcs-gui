// Sync engine behind the toolbar row (actionbar.cpp): fetch / pull / push / publish branch / force push of the current
// repository (one per repository), auto fetch, the diverged / rejected / force push dialogs and the sync commands.
#include "app/app.h"
#include "app/hotkeys.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/shell_quote.h"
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

// Sign-in is only offered for GitHub hosts: github.com, GitHub Enterprise Cloud (*.ghe.com) or a host gh already has an
// account on. Any other remote (a repository's own config) could otherwise steer the user into `gh auth login` on a
// look-alike server.
static bool tbui_sign_in_host(const char* host) {
    const u32 n = (u32)strlen(host);
    if (!strcmp(host, "github.com") || (n > 8 && !strcmp(host + n - 8, ".ghe.com"))) return true;
    const GhAuthStatus* st = repo_gh_auth();
    return st && gh_auth_knows_host(st, host);
}

void tbui_show_failure(const char* title, u8 fail, const char* message, const char* url, const char* command) {
    GhRemoteUrl u;
    if (fail == GF_AUTH && g_gh.ok && url && gh_remote_url_parse(url, &u) && gh_url_is_https(&u) && tbui_sign_in_host(u.host)) {
        github_auth_failed(u.host, message);
        return;
    }
    ui_error_show(title, message, command);
}

static i64 unix_now() { return (i64)_time64(nullptr); }

// ---- sync -----------------------------------------------------------------------------------------------------------

namespace {
struct TbSyncTask {
    TbSyncReq req;
    bool silent;                // auto fetch: errors stay quiet (auth once)
    char url[2048];             // the remote's URL (sign-in suggestion)
    char command[1536];         // "git push origin main" for the error dialog (names sh-quoted)
};
// One running sync per repository: a sync of one repository never blocks another one's buttons.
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
static UiRepoBind s_diverged_repo, s_rejected_repo, s_force_repo;      // the repository each dialog is of
static u8 s_rejected_kind;
static char s_rejected_msg[1024];
static bool s_dev_progress;             // --open sync-progress: the busy state with fixed values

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
            ui_repo_bind(&s_diverged_repo);
            s_diverged_open = true;
        } else if ((fail == GF_REJECTED || fail == GF_STALE_LEASE) && current) {
            s_rejected_kind = fail;
            snprintf(s_rejected_msg, sizeof(s_rejected_msg), "%s", t->err.msg);
            ui_repo_bind(&s_rejected_repo);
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

// op on the current repository; branch / remote null = the current branch and its remote.
static bool sync_start_ex(u8 op, u8 pull_mode, bool silent, const char* branch, const char* remote_arg) {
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
    const GitBranch* other = nullptr;           // a branch other than the current one (navigation pane)
    if (branch && strcmp(branch, repo_branch_name(s))) {
        const u32 i = git_refs_find(&s->refs, branch, false);
        if (i == ~0u) {
            free(r);
            return false;
        }
        other = &s->refs.branches.data[i];
    }
    const char* origin = git_remotes_find(&s->remotes, "origin") != ~0u ? "origin" : tbui_main_remote(s);
    const char* remote = remote_arg && remote_arg[0] ? remote_arg
                         : other ? (op == TBO_PUBLISH_BRANCH || !git_refs_str(&s->refs, other->remote)[0] ? origin : git_refs_str(&s->refs, other->remote))
                         : op == TBO_PUBLISH_BRANCH ? origin
                                                    : tbui_main_remote(s);
    snprintf(q->remote, sizeof(q->remote), "%s", remote);
    snprintf(q->branch, sizeof(q->branch), "%s", other ? git_refs_str(&s->refs, other->name) : repo_branch_name(s));
    if (op == TBO_PUSH || op == TBO_FORCE_PUSH) {
        if (other) {        // "origin/x" -> "x"
            const char* up = git_refs_str(&s->refs, other->upstream_name);
            const size_t rl = strlen(remote);
            snprintf(q->remote_branch, sizeof(q->remote_branch), "%s", !strncmp(up, remote, rl) && up[rl] == '/' ? up + rl + 1 : "");
        } else {
            snprintf(q->remote_branch, sizeof(q->remote_branch), "%s", repo_upstream_branch(s));
        }
    }
    if (op == TBO_FORCE_PUSH) snprintf(q->lease_sha, sizeof(q->lease_sha), "%s", repo_upstream_sha(s));
    q->fetch_upstream_too = op == TBO_FETCH && !(remote_arg && remote_arg[0]);
    snprintf(r->url, sizeof(r->url), "%s", repo_remote_url(s, remote));
    tbui_net_for_url(r->url, &q->net);
    r->silent = silent;
    static const char* const verbs[] = { "fetch", "pull", "push", "push --set-upstream", "push --force-with-lease" };
    char qremote[1100], qbranch[1100];
    sh_quote_arg(remote, qremote, sizeof(qremote));
    sh_quote_arg(q->branch, qbranch, sizeof(qbranch));
    if (!qremote[0] || (op >= TBO_PUSH && !qbranch[0]) ||
        snprintf(r->command, sizeof(r->command), "git %s %s%s%s", verbs[op < 5 ? op : 0], qremote, op >= TBO_PUSH ? " " : "",
                 op >= TBO_PUSH ? qbranch : "") >= (int)sizeof(r->command))
        r->command[0] = 0;      // ui_error_show treats "" as no command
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

void sync_start(u8 op, u8 pull_mode) { sync_start_ex(op, pull_mode, false, nullptr, nullptr); }
bool sync_start_branch(u8 op, const char* branch) { return sync_start_ex(op, 0, false, branch, nullptr); }
bool sync_fetch_remote(const char* remote) { return sync_start_ex(TBO_FETCH, 0, false, nullptr, remote); }

TbSync toolbar_sync_state(const RepoSnap* s) {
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

bool sync_progress(TaskInfo* info, u8* op) {
    *info = {};
    *op = TBO_FETCH;
    if (s_dev_progress) {
        snprintf(info->label, sizeof(info->label), "Pushing to origin");
        snprintf(info->text, sizeof(info->text), "Writing objects 42%% (420/1000)");
        info->fraction = 0.42f;
        *op = s_dev_op;
        return true;
    }
    const TbSyncSlot* slot = sync_slot(repo_path());
    if (!slot || !task_info(slot->task, info)) return false;
    *op = slot->op;
    return true;
}

void sync_cancel() {
    if (s_dev_progress) s_dev_progress = false;
    else if (const TbSyncSlot* slot = sync_slot(repo_path())) task_cancel(slot->task);
}

void sync_force_push_ask() {
    const RepoSnap* s = repo_snap();
    if (!s || !s->status.upstream || s->status.detached || s->status.initial || sync_busy()) return;
    if (g_settings.confirm_force_push) {
        s_force_dont_ask = false;
        ui_repo_bind(&s_force_repo);
        s_force_open = true;
    } else {
        sync_start(TBO_FORCE_PUSH, 0);
    }
}

// Background fetch every auto_fetch_minutes for the selected repository (silent; FETCH_HEAD tells when we last did).
void sync_auto_fetch() {
    const RepoSnap* s = repo_snap();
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
        sync_start_ex(TBO_FETCH, GPULL_CONFIG, true, nullptr, nullptr);
        repo_wake_at(timer_now() + interval);
    } else {
        repo_wake_at(timer_now() + (interval - (now - last)) + 1.0);
    }
}

// ---- sync dialogs -------------------------------------------------------------------------------------------------------

void toolbar_dialogs() {
    ui_repo_keep(&s_diverged_repo, &s_diverged_open);
    ui_repo_keep(&s_rejected_repo, &s_rejected_open);
    ui_repo_keep(&s_force_repo, &s_force_open);
    const RepoSnap* s = repo_snap();
    const char* branch = s ? repo_branch_name(s) : "";
    const char* remote = tbui_main_remote(s);
    if (ui_modal_begin("##diverged", "Your branch and the remote have diverged", &s_diverged_open, ui_px(450))) {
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
    if (ui_modal_begin("##rejected", stale ? "The remote branch changed" : "Push rejected", &s_rejected_open, ui_px(480))) {
        ImGui::PushTextWrapPos(0.0f);
        if (stale)
            ImGui::Text("%s/%s moved since you last fetched, so the force push was stopped to keep those commits. Fetch, look at "
                        "what changed, then decide again.", remote, s ? repo_upstream_branch(s) : "");
        else
            ImGui::Text("%s has commits that aren't on your branch yet. Pull them first (merge or rebase), then push again.", remote);
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ImGui::PushFont(g_fonts.mono, theme_mono_size());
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
    if (ui_modal_begin("##force", "Force push?", &s_force_open, ui_px(440))) {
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

void cmd_push() {
    const RepoSnap* s = repo_snap();
    const TbSync st = toolbar_sync_state(s);
    if (st.kind == TBS_PUBLISH_REPO) publish_dialog_open();
    else if (st.kind == TBS_PUBLISH_BRANCH) sync_start(TBO_PUBLISH_BRANCH, 0);
    else if (s && !s->status.detached && !s->status.initial) sync_start(TBO_PUSH, 0);
}

void cmd_pull() {
    const TbSync st = toolbar_sync_state(repo_snap());
    if (st.kind == TBS_PULL || st.kind == TBS_PUSH || st.kind == TBS_FETCH) sync_start(TBO_PULL, GPULL_CONFIG);
}

void cmd_fetch() {
    const RepoSnap* s = repo_snap();
    if (s && s->remotes.remotes.count) sync_start(TBO_FETCH, 0);
}

void cmd_force_push() { sync_force_push_ask(); }

bool toolbar_dev_open(const char* name) {
    if (!strcmp(name, "sync-progress")) s_dev_progress = true, s_dev_op = TBO_PUSH;
    else if (!strcmp(name, "diverged")) {
        ui_repo_bind(&s_diverged_repo);
        s_diverged_open = true;
    } else if (!strcmp(name, "rejected")) {
        s_rejected_kind = GF_REJECTED;
        snprintf(s_rejected_msg, sizeof(s_rejected_msg), "! [rejected] main -> main (fetch first)\nerror: failed to push some refs");
        ui_repo_bind(&s_rejected_repo);
        s_rejected_open = true;
    } else if (!strcmp(name, "force-push")) {
        ui_repo_bind(&s_force_repo);
        s_force_open = true;
    }
    // Live runs through the real task wiring (local fixtures only): the shot shows the state afterwards.
    else if (!strcmp(name, "run-fetch")) sync_start(TBO_FETCH, 0);
    else if (!strcmp(name, "run-pull")) sync_start(TBO_PULL, GPULL_CONFIG);
    else if (!strcmp(name, "run-push")) sync_start(TBO_PUSH, 0);
    else if (!strcmp(name, "run-publish-branch")) sync_start(TBO_PUBLISH_BRANCH, 0);
    else return false;
    return true;
}
