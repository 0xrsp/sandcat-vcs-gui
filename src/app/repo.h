#pragma once
// Repository session (docs/DESIGN.md §6.5): the selected repository's snapshot, built on a worker (a read task) and
// adopted in ui_poll between frames, so views never see a half-built one. Views read repo_snap() during the frame;
// the pointer stays valid until the next ui_poll (an older snapshot is freed when a newer one is adopted).
//
// Refresh triggers: completed write tasks on this repository (task observer), window activation, file-system changes
// (ReadDirectoryChangesW watcher, 300 ms debounce, .git internals filtered: repo_logic.h), F5. At most one refresh in
// flight plus one pending. Switching repositories drops the old one's tasks / results and opens the new one.
//
// GitHub part (slow): the app-wide gh login state (refreshed on activation; also what Phase 2 passes to
// gh_auth_for_url via repo_cred_for_url) and, per repository, origin's parsed URL + GhRepoInfo (fork / parent /
// default branch / permissions), cached per repository path and fetched again only on repo_refresh_github().
#include "gh/auth.h"
#include "gh/remote_url.h"
#include "gh/repos.h"
#include "git/config.h"
#include "git/refs.h"
#include "git/repo.h"
#include "git/stash.h"
#include "git/status.h"

struct RepoSnap {
    u32 gen;                    // increases with every adopted snapshot (views reload derived data when it changes)
    f64 built_at;               // timer_now() when built
    GitStatus status;           // also the branch: oid / head / upstream / ahead / behind / detached / initial
    GitRepoState state;         // merge / rebase / cherry-pick / revert in progress
    GitRefs refs;               // local + remote branches
    GitTags tags;
    GitStashList stashes;
    i32 our_stash;              // index into stashes.entries of our stash for the current branch, -1 = none
    GitRemotes remotes;
    GitStrList unpushed;        // shas on HEAD not pushed (at most 1000)
    bool has_upstream;          // which query git_unpushed ran
    char default_branch[256];   // "main" ("" when unknown)
    GitIdentity identity;       // user.name / user.email ("" when unset)
    i64 last_fetched;           // FETCH_HEAD time (unix seconds), 0 = never
    // Parts that failed (status failing fails the whole snapshot instead): the first message.
    char partial_error[512];
    GitStrList recent;          // recently checked-out local branches, newest first (at most 5; branch picker)
};

enum RepoOpenState : u8 {
    REPO_NONE,                  // no repository selected
    REPO_OPENING,               // the first snapshot is being built
    REPO_READY,                 // repo_snap() valid
    REPO_MISSING,               // the folder doesn't exist (moved / deleted): Locate / Remove
    REPO_ERROR,                 // not a repository / git failed: repo_error()
};

struct RepoGitHub {
    bool parsed;                // origin's URL is owner/name shaped (url below)
    bool is_github;             // ... on github.com or a host gh is signed in to
    GhRemoteUrl url;
    bool loading;
    bool has_info;              // info fetched
    GhRepoInfo info;
    char error[256];            // last fetch error ("" none)
    u8 fork_behavior;           // TbForkBehavior (app/toolbar_logic.h) from `lwgh.forkBehavior`, read with the info
};

// ---- lifetime (ui.cpp) ----
void repo_init(void* hwnd);
void repo_shutdown();
bool repo_poll();               // adopt results, follow the selected repository, file-system triggers; true = changed
void repo_app_activated();      // refresh + gh login state

// ---- state (UI thread) ----
u8 repo_state();                // RepoOpenState
const char* repo_path();        // the open repository's path as listed in the settings (null: none)
const char* repo_error();       // REPO_ERROR / REPO_MISSING message
const GitRepoInfo* repo_info(); // from opening: toplevel, git dir, bare, shallow, object format (HEAD: use the status)
const RepoSnap* repo_snap();    // null until the first snapshot
bool repo_refreshing();         // a refresh is in flight
const RepoGitHub* repo_github();
const GhAuthStatus* repo_gh_auth();     // null until loaded (or gh missing)
bool repo_gh_auth_loading();

// ---- actions (UI thread) ----
void repo_refresh();            // F5 and after changes the watcher can't see
void repo_refresh_github();     // re-fetch the gh login state + this repository's GitHub info
void repo_reopen();             // forget everything about the current repository and open it again (Locate)
// The credential override for a network task on `url` (copy the strings into the task's request): true with
// GitRun.cred_host / cred_helper values when gh is signed in to the URL's host. Never runs gh (uses repo_gh_auth()).
bool repo_cred_for_url(const char* url, char* host, u32 host_cap, char* helper, u32 helper_cap);
// The fork behaviour was just written to the repository's config: update the cached RepoGitHub.
void repo_set_fork_behavior(u8 behavior);

// ---- timing (UI thread) ----
// The idle loop sleeps until a message arrives: this posts one (WM_TIMER) at timer_now() time `t`, so time-based work
// (auto fetch, CI checks polling) runs without frames in between. The earliest pending time wins.
void repo_wake_at(f64 t);
bool repo_window_active();      // the main window is the foreground window

// ---- snapshot helpers ----
const char* repo_branch_name(const RepoSnap* s);    // current branch, "" when detached
const char* repo_head_short(const RepoSnap* s, char* buf, u32 cap);     // 7-char sha ("" when unborn)
const char* repo_upstream_remote(const RepoSnap* s); // remote of the upstream ("origin"), "" when none
const GitBranch* repo_head_branch(const RepoSnap* s);   // the current local branch's record, null when detached / unborn
// The upstream's branch name on its remote ("main" of "origin/main"), "" when none.
const char* repo_upstream_branch(const RepoSnap* s);
const char* repo_upstream_sha(const RepoSnap* s);   // sha of the remote-tracking ref of the upstream, "" when unknown
const char* repo_remote_url(const RepoSnap* s, const char* remote);     // fetch URL of a remote, "" when missing
bool repo_worktree_dirty(const RepoSnap* s);        // uncommitted changes (tracked or untracked; ignored files don't count)
