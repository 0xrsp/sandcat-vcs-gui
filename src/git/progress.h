#pragma once
// What git says on stderr, interpreted (git runs with LC_ALL=C, so the words are stable):
//  - GitProgress: a state machine over the `--progress` stream of clone / fetch / pull / push / checkout. Feed raw
//    stderr chunks as they arrive (split anywhere; lines end in '\r' or '\n'); it keeps the current phase + percent,
//    one overall fraction 0..1 (phase bands per operation, like GitHub Desktop) and a short text line, and calls a
//    ProgressFn (core/err.h) for every complete line. Pure: no git process, no globals.
//  - GitFailKind: the kind of a failed git run (authentication, rejected push, diverged pull, local changes, ...),
//    so the GUI can offer the right follow-up (sign in, pull first, merge / rebase, stash).
//  - GitOpResult: outcome of the write operations of branch.h / merge.h / stash.h / tag.h / remote.h.
#include "core/err.h"
#include "core/proc.h"

// ---- progress ----

enum GitProgressOp : u8 { GPO_GENERIC, GPO_CLONE, GPO_FETCH, GPO_PULL, GPO_PUSH, GPO_CHECKOUT };

enum GitProgressPhase : u8 {
    GPP_NONE,
    GPP_REMOTE_ENUMERATE,   // "remote: Enumerating objects" (server side of fetch / clone)
    GPP_REMOTE_COUNT,       // "remote: Counting objects"
    GPP_REMOTE_COMPRESS,    // "remote: Compressing objects"
    GPP_RECEIVE,            // "Receiving objects"
    GPP_RESOLVE,            // "Resolving deltas"
    GPP_ENUMERATE,          // "Enumerating objects" (push)
    GPP_COUNT,              // "Counting objects" (push)
    GPP_COMPRESS,           // "Compressing objects" (push)
    GPP_WRITE,              // "Writing objects" (push)
    GPP_REMOTE_RESOLVE,     // "remote: Resolving deltas" (push)
    GPP_CHECKOUT,           // "Updating files" / "Checking out files"
    GPP_LFS_FILTER,         // "Filtering content" (LFS smudge during checkout)
    GPP_LFS_DOWNLOAD,       // "Downloading LFS objects"
    GPP_LFS_UPLOAD,         // "Uploading LFS objects" (pre-push hook)
    GPP_PHASE_COUNT
};

// One parsed line: "[remote: ]<Title>: <pct>% (<cur>/<total>)[, ...][, done.]" or "[remote: ]<Title>: <n>[, done.]".
struct GitProgressLine {
    u8 phase;               // GitProgressPhase (GPP_NONE: a "Title: ..." line of an unknown title)
    bool remote;            // "remote: " prefix
    bool has_percent;
    bool done;              // ", done." at the end
    u32 percent;            // 0..100
    u64 cur, total;         // (cur/total), or the plain count in cur
};

struct GitProgress {
    u8 op;                  // GitProgressOp: which phase bands make up the overall fraction
    ProgressFn fn;          // may be null (state only)
    void* user;
    // State after the last complete line:
    u8 phase;               // last progress phase seen (GPP_NONE before the first)
    u32 percent;
    u64 cur, total;
    f32 fraction;           // overall 0..1, never goes back; -1 until a phase of this op was seen
    char text[160];         // last non-empty line, cleaned: no escapes / control bytes, trimmed, valid UTF-8 cut
    u32 lines;              // complete non-empty lines seen
    // Line assembly:
    char line[512];
    u32 line_len;
    bool overflow;          // current line longer than `line`: ignored up to its terminator
};

void git_progress_init(GitProgress* p, u8 op, ProgressFn fn, void* user);
// Feeds stderr bytes (any split). Each completed line updates the state and calls fn.
void git_progress_feed(GitProgress* p, const char* data, u32 len);
// GitRun.on_stderr adapter: user = GitProgress*.
void git_progress_on_stderr(void* user, const char* data, u32 len);
// Parses one line (no terminator; escapes allowed). False when it isn't a "<Title>: <number>..." line.
bool git_progress_parse_line(const char* s, u32 len, GitProgressLine* out);
const char* git_progress_phase_name(u8 phase);

// ---- failures ----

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
    GF_LOCAL_CHANGES,       // uncommitted / untracked files would be overwritten (switch, merge, pull, stash apply)
    GF_UNMERGED,            // unresolved conflicts or an operation (merge / rebase / cherry-pick) is in progress
    GF_NOT_FULLY_MERGED,    // branch -d of an unmerged branch: offer force delete
    GF_DIRTY,               // switch refused because of uncommitted changes (our own check, mode "refuse")
    GF_EXISTS,              // branch / tag / remote / clone destination already exists
    GF_NO_UPSTREAM,         // pull / push without a tracking branch
    GF_EMPTY,               // cherry-pick / revert produced an empty commit (the operation stays in progress)
    GF_KIND_COUNT
};

// Classifies a failed run from its flags, stderr and stdout.
u8 git_fail_classify(const ProcResult* r);
const char* git_fail_name(u8 kind);

// ---- operation results ----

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

const char* git_outcome_name(u8 outcome);

// For implementers: err = git's message (plus " ! [rejected] ..." push lines), out->fail = classified kind.
// Always returns false: `return git_op_fail(&r, out, err);` (r is not freed here).
bool git_op_fail(const ProcResult* r, GitOpResult* out, Err* err);
// A ref / remote / URL argument that can't be mistaken for an option: non-null, non-empty, no leading '-', no
// control characters.
bool git_arg_ok(const char* s);
