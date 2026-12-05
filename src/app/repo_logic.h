#pragma once
// Pure parts of the repository session (app/repo.*), without ImGui or a window, unit-tested in
// tests/test_repo_session.cpp and timed by `lw-gh-cli bench`: the snapshot and how it is built (parts, concurrent git
// calls, unchanged parts copied from the previous one), refresh coalescing, debouncing of file-system events, which
// changed paths matter for which parts, and the watcher's ignored-path filter (docs/DESIGN.md §6.5, §12).
#include "zc/hashmap.h"
#include "git/config.h"
#include "git/refs.h"
#include "git/repo.h"
#include "git/stash.h"
#include "git/status.h"
#include "git/worktree.h"
#include <atomic>

// Paths git ignores (from the snapshot's status): the watcher drops events under them. "dir/" entries cover
// everything below; lookups are ASCII case-insensitive with '\\' = '/'.
struct RepoIgnoreSet {
    Vec<char> text;             // normalised paths, NUL-separated (offset 0 = "")
    Vec<u32> paths;             // offsets into text
    Vec<u8> is_dir;             // per path
    HashMap map;                // hash of a normalised path -> index into paths
};
void repo_ignore_build(RepoIgnoreSet* s, const GitStrList* ignored);
bool repo_ignore_has(const RepoIgnoreSet* s, const char* rel);     // rel (or a folder above it) is ignored
void repo_ignore_free(RepoIgnoreSet* s);

struct RepoSnap {
    u32 gen;                    // increases with every adopted snapshot (views reload derived data when it changes)
    f64 built_at;               // timer_now() when built
    GitStatus status;           // also the branch: oid / head / upstream / ahead / behind / detached / initial
    GitRepoState state;         // merge / rebase / cherry-pick / revert in progress
    GitRefs refs;               // local + remote branches; ahead / behind only on the HEAD branch (from status)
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
    u32 parts;                  // RepoPart bits run for this snapshot (the others were copied from the previous one)
    GitStrList ignored;         // ignored paths ('!' entries of status, "dir/" for whole folders; not in status)
    GitWtList worktrees;        // main first; empty when listing failed (partial_error)
    RepoIgnoreSet ignore;       // the same as a lookup set (watcher filter)
};

// What a refresh re-reads. The repository state files and FETCH_HEAD's time are read every time (no process).
enum RepoPart : u32 {
    RP_STATUS = 1u << 0,        // git status (+ ignored paths)
    RP_BRANCHES = 1u << 1,      // for-each-ref heads + remotes, default branch
    RP_RECENT = 1u << 2,        // recent branches (HEAD reflog)
    RP_TAGS = 1u << 3,
    RP_STASH = 1u << 4,
    RP_REMOTES = 1u << 5,
    RP_UNPUSHED = 1u << 6,
    RP_IDENTITY = 1u << 7,
    RP_WORKTREES = 1u << 8,     // git worktree list
    RP_ALL = 0x1FFu,
    RP_FILES = 1u << 9,         // watcher result only: state files / FETCH_HEAD changed (no git part needed)
};

constexpr u32 REPO_SNAP_THREADS = 4;    // git processes at once per snapshot

struct RepoSnapReq {
    const char* repo;
    const char* git_dir;        // ignored with `open` (state files and FETCH_HEAD: both per worktree)
    // Opening: git_repo_open into *open as one more concurrent job (its 3 calls overlap the snapshot's); the git dirs
    // then come from it. Failing to open fails the build with its message and leaves *open zeroed.
    GitRepoInfo* open;
    u32 parts;                  // RepoPart bits to run; the others must be in the snapshot already (repo_snap_copy)
    u32 threads;                // concurrent git calls (0 / 1 = one after the other)
    std::atomic<bool>* cancel;  // may be null
};

RepoSnap* repo_snap_new();                  // zeroed, our_stash = -1; null when out of memory
void repo_snap_free(RepoSnap* s);           // null is fine
// Deep copies of the given parts of `from` into `to` (a fresh snapshot); false when out of memory.
bool repo_snap_copy(const RepoSnap* from, u32 parts, RepoSnap* to);
// Runs the requested parts (independent git calls concurrently) into s and reads the state files. Everything but
// status is best effort: a failing part leaves its table empty and notes the first message in partial_error.
bool repo_snap_build(const RepoSnapReq* q, RepoSnap* s, Err* err);

// At most one refresh in flight plus one pending: a trigger while one runs only marks it pending (OR-ing its
// parts), and when it ends the pending one starts (so the snapshot always ends up newer than the last trigger).
struct RepoRefreshGate {
    bool in_flight;
    bool pending;
    u32 pending_parts;
};
bool repo_gate_request(RepoRefreshGate* g, u32 parts = RP_ALL);    // true: start a refresh of `parts` now
bool repo_gate_done(RepoRefreshGate* g, u32* parts = nullptr);      // the running one ended; true: start the pending one
void repo_gate_reset(RepoRefreshGate* g);       // another repository: forget both

// File-system events fire a refresh after `quiet` seconds without another event.
struct RepoDebounce {
    f64 last_event;
    bool armed;
};
void repo_debounce_event(RepoDebounce* d, f64 now);
bool repo_debounce_fire(RepoDebounce* d, f64 now, f64 quiet);     // true once per burst, when quiet enough
f64 repo_debounce_wait(const RepoDebounce* d, f64 now, f64 quiet);  // seconds until it may fire (< 0: not armed)

// The RepoPart bits a change at `rel` (relative to the working tree root, '/' or '\\') can affect, 0 = none:
// working files and .git/index -> status; HEAD -> status, branches, unpushed, recent; refs/heads, refs/remotes ->
// status, branches, unpushed; refs/tags -> tags; refs/stash, logs/refs/stash -> stash; packed-refs -> all of those;
// config -> remotes, identity, branches (upstreams), status, unpushed; info/exclude -> status; MERGE_HEAD /
// CHERRY_PICK_HEAD / REVERT_HEAD / REBASE_HEAD / rebase-merge / rebase-apply / sequencer -> files + status;
// FETCH_HEAD -> files; worktrees/<name> added / removed / locked -> worktrees, another worktree's HEAD -> branches +
// worktrees. Never *.lock files, other .git internals or nested repositories' .git internals.
u32 repo_watch_parts(const char* rel);
// The same for a change at `rel` relative to the shared git dir (GitRepoInfo.common_dir), watched on its own when the
// git dir isn't inside the working tree (a linked worktree). own = this worktree's folder under worktrees/ ("" = the
// main worktree: HEAD, index, FETCH_HEAD, ... at the top are ours; else they are the main worktree's and only its
// HEAD matters, for the branches checked out elsewhere).
u32 repo_watch_parts_git(const char* rel, const char* own);
// own for repo_watch_parts_git: the folder name of git_dir under <common_dir>/worktrees/, "" when git_dir is not
// there (main worktree, separate git dir). False when it doesn't fit.
bool repo_worktree_own(const char* git_dir, const char* common_dir, char* out, u32 cap);
// `path` is `dir` or below it ('/' = '\\', ASCII case-insensitive).
bool repo_path_under(const char* path, const char* dir);
inline bool repo_watch_relevant(const char* rel) { return repo_watch_parts(rel) != 0; }
