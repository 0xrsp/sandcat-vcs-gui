#pragma once
// History / compare logic without ImGui: the paged commit list model, the git work behind the History tab's task
// bodies (pages, search, commit / stash details, file diffs) and the commit context-menu operations. Compiled into
// lw-gh-tests by cmake/tests_history.cmake (tests/test_history_logic.cpp).
#include "core/hashmap.h"
#include "git/diff.h"
#include "git/log.h"
#include "git/progress.h"
#include <atomic>

// ---- paged commit list -----------------------------------------------------------------------------------------
// Pages of one fixed revision (a sha or a "sha..sha" range), so pages line up exactly even while new commits arrive
// (the caller reloads when the tip moves). The first page is `git log --max-count=M <rev>`; the next ones continue
// the walk where it stopped: `git log --stdin` from the list's frontier (parents of listed commits not listed yet =
// git's queue at that point; ranges add "^<left>"), so a deep page costs the same as the first (`--skip=N` walked and
// formatted the N skipped commits again). Commits already listed are dropped, so clock skew can't duplicate rows.
// Pages grow as the list gets longer (300, then up to 10000).

constexpr u32 HIST_FIRST_PAGE = 300;
constexpr u32 HIST_MAX_PAGE = 10000;
u32 hist_page_size(u32 loaded);             // max_count of the next page when `loaded` commits are listed

struct HistRow {
    u32 page;                               // index into HistList.pages
    u32 index;                              // commit index in that page
};

struct HistList {
    Vec<GitLog> pages;
    Vec<HistRow> rows;                      // display order
    HashMap by_sha;                         // hash64(sha) -> row
    bool complete;                          // the last page came back short: nothing more to load
    Vec<char> frontier;                     // "sha\n" lines: parents of listed commits that aren't listed yet
    u32 frontier_count;
    bool frontier_lost;                     // out of memory while building it: continue with --skip
};
void hist_list_free(HistList* l);
// Appends a page; its ownership moves into the list (*page is zeroed). Commits already listed are skipped (a page
// never repeats rows). A page shorter than `requested` marks the list complete (unless git_log stopped it at its byte
// cap: GitLog.truncated).
void hist_list_append(HistList* l, GitLog* page, u32 requested);
inline u32 hist_list_count(const HistList* l) { return l->rows.count; }
const GitLog* hist_list_log(const HistList* l, u32 row);
const GitCommit* hist_list_commit(const HistList* l, u32 row);
const char* hist_list_sha(const HistList* l, u32 row);
i32 hist_list_find(const HistList* l, const char* sha);    // row, -1 when not listed

// A set of shas (the snapshot's unpushed list) for per-row lookups: hash -> index into the list, verified.
struct HistShaSet {
    HashMap map;
    const GitStrList* list;
};
void hist_sha_set_build(HistShaSet* s, const GitStrList* list);
bool hist_sha_set_has(const HistShaSet* s, const char* sha);
void hist_sha_set_free(HistShaSet* s);

// One page: `git log --skip=skip --max-count=count <rev>` (rev: sha or range; never HEAD, see above).
bool hist_load_page(const char* repo, const char* rev, u32 skip, u32 count, std::atomic<bool>* cancel, GitLog* out, Err* err);
// The page after a list: `git log --stdin --max-count=count` of the list's frontier (a copy of HistList.frontier, so
// it can run on a worker) plus "^<left>" of a "left..right" rev. False for "a...b" revs (use hist_load_page) and an
// empty frontier (nothing more).
bool hist_load_after(const char* repo, const char* rev, const char* frontier, u32 frontier_len, u32 count,
                     std::atomic<bool>* cancel, GitLog* out, Err* err);
// Whether hist_load_after can continue `rev` (no symmetric "..." range).
bool hist_can_continue(const char* rev);

// ---- details -------------------------------------------------------------------------------------------------------

// What the content pane shows: a commit (vs its first parent) or a stash as a pseudo-commit.
struct HistDetail {
    GitCommitDetail d;                      // log.commits[0] + files (stash: subject = message, files from the stash)
    bool stash;
    u32 stash_index;
    char sha[72];                           // the commit / stash commit
    char parent[72];                        // first parent ("" for a root commit); stash: its base commit
    char untracked_sha[72];                 // stash: the untracked-files commit ("" none)
    Vec<u8> untracked;                      // stash: per file, from the untracked-files commit
    u32 added, removed;                     // sums over the files (commits only; stashes have no numstat)
};
void hist_detail_free(HistDetail* d);
bool hist_load_commit(const char* repo, const char* sha, HistDetail* out, Err* err);
// stash@{index}; expect_sha (may be null) guards against a changed stash list.
bool hist_load_stash(const char* repo, u32 index, const char* expect_sha, HistDetail* out, Err* err);
// Everything needed to diff one file of a detail (copied, so a request doesn't depend on the detail's lifetime).
struct HistFileRef {
    bool stash;
    bool untracked;             // stash: from the untracked-files commit
    char sha[72];               // commit / stash commit
    char untracked_sha[72];
    char path[1024];
    char old_path[1024];        // renames / copies: the source ("" otherwise)
};
bool hist_file_ref(const HistDetail* d, u32 file, HistFileRef* out);
// The diff of one file (commit: vs first parent; stash: base vs stash, untracked: empty tree vs untracked commit).
bool hist_load_file_diff(const char* repo, const HistFileRef* f, const DiffOpts* opts, DiffFile* out, Err* err);
// DiffFileStatus of a diff-tree / name-status letter (the same values as theme.h BadgeKind for these).
u8 hist_badge_of(char status);

// ---- operations (context menu / compare) ---------------------------------------------------------------------------

enum HistOpKind : u8 {
    HOP_REVERT,             // git revert <sha>
    HOP_CREATE_BRANCH,      // git branch <name> <sha> (+ switch)
    HOP_CREATE_TAG,         // git tag [-a] <name> <sha>
    HOP_DELETE_TAG,         // git tag -d <name>
    HOP_CHERRY_PICK,        // switch to <name> (unless current), cherry-pick <sha>
    HOP_RESET,              // git reset --soft|--mixed|--hard <sha>
    HOP_CHECKOUT,           // git switch --detach <sha>
    HOP_MERGE,              // git merge <name>
    HOP_SQUASH,             // git merge --squash <name>
    HOP_REBASE,             // git rebase <name>
    HOP_COUNT
};

struct HistOp {
    u8 kind;                // HistOpKind
    u8 reset_mode;          // GitResetMode (HOP_RESET)
    bool checkout;          // HOP_CREATE_BRANCH: switch to the new branch
    char sha[72];
    char name[256];         // branch / tag name; cherry-pick target branch; merge / rebase branch
    char current[256];      // HOP_CHERRY_PICK: the current branch ("" detached)
    char message[2048];     // HOP_CREATE_TAG: annotated tag message ("" = lightweight)
};

// Runs the operation. Conflicts are an outcome (res->outcome == GO_CONFLICTS, true), not a failure.
bool hist_op_run(const char* repo, const HistOp* op, GitOpResult* res, Err* err);
const char* hist_op_label(u8 kind);         // progress label: "Reverting commit", ...
const char* hist_op_fail_title(u8 kind);    // error dialog title: "Revert failed", ...

// A branch / tag name from what the user typed, GitHub Desktop style: whitespace and characters git refuses become
// '-', runs of '-' collapse, no leading '-' / '.', no trailing '/' / '.' / ".lock", no "..", "@{" or "//".
void hist_sanitize_ref_name(const char* in, char* out, u32 cap);
