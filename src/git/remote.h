#pragma once
// Network operations and remote configuration: `git fetch`, `git pull`, `git push --porcelain`, `git clone`, and
// `git remote add / remove / rename / set-url`. Every network call runs with `--progress` (parsed by git/progress.h
// into one fraction + a text line for the caller's ProgressFn), can be cancelled (the whole process tree is killed),
// and takes an optional per-call credential override (GitRemoteAuth -> GitRun.cred_host / cred_helper; the gh layer
// fills it for GitHub hosts). Failures carry a GitFailKind (auth, rejected, diverged, ...) in GitOpResult.fail.
#include "git/progress.h"
#include <atomic>

// HTTPS credentials for one host from a specific helper, this call only (both null: the user's own git setup).
struct GitRemoteAuth {
    const char* cred_host;      // "github.com"
    const char* cred_helper;    // gh_git_credential(): `!"C:/.../gh.exe" auth git-credential`
};

// Common parameters of network operations (the struct and every member may be null / zero).
struct GitNetOpts {
    const GitRemoteAuth* auth;
    ProgressFn progress;        // called from git's stderr reader thread
    void* user;
    std::atomic<bool>* cancel;
    u32 timeout_ms;             // 0 = none
};

enum GitFetchTags : u8 { GFT_DEFAULT, GFT_ALL, GFT_NONE };     // (git default) / --tags / --no-tags

struct GitFetchOpts {
    const char* remote;         // null + !all: git's default (the branch's remote, else origin)
    bool all;                   // --all (every remote)
    bool prune;                 // --prune
    u8 tags;                    // GitFetchTags
};

// `git fetch --progress [--prune] [--tags|--no-tags] (--all | -- <remote>)`. out->outcome: GO_DONE.
bool git_fetch(const char* repo, const GitFetchOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err);

enum GitPullMode : u8 {
    GPULL_CONFIG,               // no flag: git decides from pull.rebase / pull.ff / branch.<name>.rebase
    GPULL_FF_ONLY,              // --ff-only
    GPULL_MERGE,                // --no-rebase
    GPULL_REBASE,               // --rebase
};

struct GitPullOpts {
    const char* remote;         // null: the branch's upstream (then branch must be null too)
    const char* branch;         // remote branch name to pull
    u8 mode;                    // GitPullMode
};

// `git pull --progress [mode] [-- <remote> [<branch>]]`.
// outcome: GO_UP_TO_DATE / GO_FAST_FORWARD / GO_MERGED / GO_REBASED, or GO_CONFLICTS (returns true; the repository
// is in merge / rebase state). Diverged without a reconcile mode (or ff-only impossible) -> false, fail GF_DIVERGED.
bool git_pull(const char* repo, const GitPullOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err);

struct GitPushOpts {
    const char* remote;         // required ("origin")
    const char* branch;         // local branch name; null = the current branch (HEAD must be on a branch)
    const char* remote_branch;  // destination name; null = same as branch
    bool set_upstream;          // --set-upstream
    bool force_with_lease;      // --force-with-lease=refs/heads/<remote_branch>[:<lease_sha>]
    const char* lease_sha;      // expected remote sha; null = git's remote-tracking ref value
    bool follow_tags;           // --follow-tags
};

// `git push --porcelain --progress [...] -- <remote> refs/heads/<branch>:refs/heads/<remote_branch>`.
// outcome GO_UP_TO_DATE when nothing changed, else GO_DONE. Rejections: GF_REJECTED (non-fast-forward / fetch first),
// GF_STALE_LEASE (force-with-lease expectation failed).
bool git_push(const char* repo, const GitPushOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err);
// Pushes a list of raw refspecs (`:refs/heads/x` deletes). Used by branch / tag remote operations.
bool git_push_refspecs(const char* repo, const char* remote, const char* const* refspecs, u32 count,
                       const GitNetOpts* net, GitOpResult* out, Err* err);

struct GitCloneOpts {
    const char* url;
    const char* dir;                // absolute destination path (must not exist, or be an empty directory)
    const char* branch;             // -b <branch>; null = remote HEAD
    bool recurse_submodules;        // --recurse-submodules
};

// `git clone --progress [-b <branch>] [--recurse-submodules] -- <url> <dir>`.
// A clone that fails or is cancelled leaves no partial checkout: a destination it created is removed, a destination
// that was an empty directory is emptied again.
bool git_clone(const GitCloneOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err);

// `git remote add -- <name> <url>` / `remove` / `rename` / `set-url [--push]`. Existing names -> GF_EXISTS.
bool git_remote_add(const char* repo, const char* name, const char* url, GitOpResult* out, Err* err);
bool git_remote_remove(const char* repo, const char* name, GitOpResult* out, Err* err);
bool git_remote_rename(const char* repo, const char* old_name, const char* new_name, GitOpResult* out, Err* err);
bool git_remote_set_url(const char* repo, const char* name, const char* url, bool push_url, GitOpResult* out, Err* err);
