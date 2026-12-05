#pragma once
// git.exe front end (docs/DESIGN.md §6.2). Every git operation is one git child process with machine-readable output
// (porcelain v2, -z, custom --format with NUL / 0x1E separators); nothing here links a git library.
// Each area has its own file + header (status, log, refs, diff, index, commit, branch, merge, stash, remote, ...);
// they all run git through git_run, which adds the fixed environment and options below.
#include "core/err.h"
#include "zc/proc.h"

constexpr u32 GIT_MIN_MAJOR = 2, GIT_MIN_MINOR = 35;    // porcelain v2 + --no-optional-locks + `git switch`

struct GitEnv {
    char exe[1024];         // UTF-8 path of git.exe
    u32 version[3];         // 2.56.1 -> {2, 56, 1}
    bool ok;                // found and new enough
    char error[256];        // why not
};
extern GitEnv g_git;

// Finds git (override path if non-empty, else PATH), reads `git --version`. Call once at startup (and again when the
// user changes the path in settings).
bool git_env_init(const char* exe_override);

struct GitRun {
    const char* cwd;                    // repository working directory (or any dir for clone / init / version)
    const char* const* args;            // git subcommand + arguments (no leading "git")
    u32 arg_count;
    const u8* stdin_data;
    u64 stdin_size;
    void (*on_stderr)(void* user, const char* data, u32 len);  // progress (reader thread), see remote.h
    void* user;
    std::atomic<bool>* cancel;
    u32 timeout_ms;                     // 0 = none
    const char* const* env;             // extra "NAME=value" on top of the fixed ones
    u32 env_count;
    // HTTPS credentials for one host from another helper, for this call only (user config untouched):
    // `-c credential.https://<host>.helper= -c credential.https://<host>.helper=<helper>`.
    // The gh layer fills this with `!"<gh.exe>" auth git-credential` for GitHub hosts (gh/gh.h gh_git_credential).
    const char* cred_host;
    const char* cred_helper;
    u64 max_stdout;                     // 0 = no limit; else ProcOpts.max_stdout (stop + kill, r->out_limited)
};

// Runs git with: `-c core.quotepath=false -c color.ui=false -c core.editor=: ...` and the environment
// GIT_TERMINAL_PROMPT=0, GIT_OPTIONAL_LOCKS=0, GIT_PAGER=cat, GIT_EDITOR=:, LC_ALL=C (English messages; output we parse
// never depends on the locale), GIT_ASKPASS / SSH_ASKPASS unset so nothing prompts on a console we don't have, and
// inherited variables that would redirect the call (GIT_DIR, GIT_WORK_TREE, GIT_INDEX_FILE, GIT_OBJECT_DIRECTORY,
// GIT_*_PATHSPECS, GIT_EXTERNAL_DIFF, ...) cleared. True on exit code 0. `r` always needs proc_result_free.
bool git_run(const GitRun* g, ProcResult* r);
// Convenience: args only, in `cwd`, no stdin / progress / cancel.
bool git_simple(const char* cwd, const char* const* args, u32 arg_count, ProcResult* r);
// A host for GitRun.cred_host: [A-Za-z0-9.-] with an optional ":port", 1..253 chars, not starting with '-' / '.'.
bool git_cred_host_ok(const char* host);
// git_simple + its stdout with trailing whitespace trimmed into out[cap] ("rev-parse HEAD", "symbolic-ref HEAD").
// False (err = git's message, or why the output didn't fit / was empty) when git fails, prints nothing or more than
// cap - 1 bytes.
bool git_out_line(const char* cwd, const char* const* args, u32 arg_count, char* out, u32 cap, Err* err);

// The user-facing message of a failed run: the "fatal: ..." / "error: ..." lines of stderr (all of stderr when there
// are none, then r->error). Always NUL-terminated, trimmed.
void git_error_text(const ProcResult* r, char* out, u32 cap);
// err->msg = git_error_text(r) (no-op when err is null). Typical use:
//     if (!git_run(&g, &r)) { git_err(err, &r); proc_result_free(&r); return false; }
void git_err(Err* err, const ProcResult* r);

// ---- results of write operations (branch.h, merge.h, stash.h, tag.h, remote.h; classified in progress.h) ----

enum GitFailKind : u8 {
    GF_NONE,                // success
    GF_ERROR,               // anything not recognised below: show the message
    GF_CANCELLED,           // the cancel flag was set
    GF_TIMEOUT,
    GF_AUTH,                // authentication failed / no credentials / HTTP 401 / 403 / publickey: suggest signing in
    GF_REPO_NOT_FOUND,      // "Repository not found" (also what GitHub says to signed-out users for private repos)
    GF_NETWORK,             // could not resolve host / connect
    GF_DIVERGED,            // pull: branches diverged and no reconcile mode / ff-only impossible: offer merge / rebase
    GF_REJECTED,            // push: non-fast-forward / fetch first / ref already exists: pull first or force
    GF_STALE_LEASE,         // push --force-with-lease: the remote ref is not what we expected
    GF_LOCAL_CHANGES,       // uncommitted / untracked files would be overwritten (switch, merge, pull, stash apply), or
                            // `worktree remove` of a worktree with changes
    GF_UNMERGED,            // unresolved conflicts or an operation (merge / rebase / cherry-pick) is in progress
    GF_NOT_FULLY_MERGED,    // branch -d of an unmerged branch: offer force delete
    GF_DIRTY,               // switch refused because of uncommitted changes (our own check, mode "refuse")
    GF_EXISTS,              // branch / tag / remote / clone destination already exists
    GF_NO_UPSTREAM,         // pull / push without a tracking branch
    GF_EMPTY,               // cherry-pick / revert produced an empty commit (the operation stays in progress)
    GF_IN_WORKTREE,         // the branch is checked out in another worktree (switch / delete / worktree add)
    GF_KIND_COUNT
};

enum GitOutcome : u8 {
    GO_DONE,                // done (no finer state)
    GO_UP_TO_DATE,          // nothing to merge / pull / rebase / push
    GO_FAST_FORWARD,
    GO_MERGED,              // merge commit made (or squash staged)
    GO_REBASED,
    GO_CONFLICTS,           // stopped with conflicts: not a failure; the repo is in merge / rebase / ... state
    GO_NOTHING,             // stash push with no local changes
    GO_STASHED,             // switch in "leave changes" mode stashed them, then switched
};

struct GitOpResult {
    u8 fail;                // GitFailKind when the call returned false, GF_NONE otherwise
    u8 outcome;             // GitOutcome when it returned true
};
