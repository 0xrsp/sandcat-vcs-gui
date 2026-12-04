#pragma once
// What git says on stderr, interpreted (git runs with LC_ALL=C, so the words are stable):
//  - GitProgress: a state machine over the `--progress` stream of clone / fetch / pull / push / checkout. Feed raw
//    stderr chunks as they arrive (split anywhere; lines end in '\r' or '\n'); it keeps the current phase + percent,
//    one overall fraction 0..1 (phase bands per operation, like GitHub Desktop) and a short text line, and calls a
//    ProgressFn (core/err.h) for every complete line. Pure: no git process, no globals.
//  - GitFailKind (git/git.h): the kind of a failed git run (authentication, rejected push, diverged pull, local
//    changes, ...), so the GUI can offer the right follow-up (sign in, pull first, merge / rebase, stash).
//  - GitOpResult (git/git.h): outcome of the write operations of branch.h / merge.h / stash.h / tag.h / remote.h.
#include "git/git.h"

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

// ---- failures (GitFailKind, git/git.h) ----

// Classifies a failed run from its flags, stderr and stdout.
u8 git_fail_classify(const ProcResult* r);
const char* git_fail_name(u8 kind);

// ---- operation results (GitOutcome / GitOpResult, git/git.h) ----

const char* git_outcome_name(u8 outcome);

// For implementers: err = git's message (plus " ! [rejected] ..." push lines), out->fail = classified kind.
// Always returns false: `return git_op_fail(&r, out, err);` (r is not freed here).
bool git_op_fail(const ProcResult* r, GitOpResult* out, Err* err);
// For implementers: *out = { GF_NONE, outcome } (out may be null).
void git_op_ok(GitOpResult* out, u8 outcome);
// For implementers: err = "invalid <what>: '<s>'", out = { GF_ERROR, GO_DONE }. Always returns false.
bool git_op_bad_arg(const char* what, const char* s, GitOpResult* out, Err* err);
// A ref / remote / URL argument that can't be mistaken for an option: non-null, non-empty, no leading '-', no
// control characters.
bool git_arg_ok(const char* s);
// A remote URL / clone source: git_arg_ok and not a transport that runs a command (`ext::<command>`, `fd::`).
// Every place that hands a URL from the user or from GitHub to git (clone, remote add, set-url) checks it.
bool git_url_ok(const char* url);
