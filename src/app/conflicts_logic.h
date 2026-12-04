#pragma once
// Conflicts mode logic without ImGui (tests/test_changes_logic.cpp): which branch / commit each side of a conflict
// is (git's "ours" / "theirs" swap meaning in a rebase), the merge message to prefill, the marker counts, and the
// task body of every conflict action (take a side, mark resolved, continue, abort, skip).
#include "git/merge.h"
#include "git/refs.h"
#include "git/status.h"

// Display names of git's two sides for the operation in progress:
//   merge        ours = the current branch,           theirs = the merged branch (from MERGE_MSG) / commit
//   rebase       ours = the branch rebased onto,      theirs = the branch being rebased
//   cherry-pick  ours = the current branch,           theirs = "commit abc1234"
//   revert       ours = the current branch,           theirs = "the revert of abc1234"
//   none         ours = the current branch,           theirs = "the stash" (conflicts from restoring a stash)
struct ConflictNames {
    char ours[256];
    char theirs[256];
};
void conflict_names(const GitRepoState* st, const GitStatus* status, const GitRefs* refs, ConflictNames* out);
// The merge commit message to prefill: MERGE_MSG without its '#' comment lines and trailing blank lines.
void conflict_merge_message(const char* merge_msg, char* out, u32 cap);
u8 conflict_seq_op(u8 repo_op);                 // GitRepoOp -> GitSeqOp (GSEQ_NONE when it can't be continued here)
const char* conflict_op_verb(u8 repo_op);       // "merge", "rebase", "cherry-pick", "revert", "" (none)

// Conflict marker counts of working files (~0u: unreadable).
void conflict_markers_run(const char* repo, const char* const* paths, u32 count, u32* out);

enum ConflictAction : u8 { CONFLICT_TAKE_OURS, CONFLICT_TAKE_THEIRS, CONFLICT_MARK_RESOLVED, CONFLICT_CONTINUE, CONFLICT_ABORT, CONFLICT_SKIP };

struct ConflictReq {
    char repo[1024];
    u8 action;                  // ConflictAction
    u8 op;                      // GitRepoOp in progress (continue / abort / skip)
    Vec<char> paths;            // NUL-separated: take / mark resolved: the files; continue: unmerged files to mark first
    u32 path_count;
    char message[16384];        // continue of a merge: the commit message ("" = git's MERGE_MSG)
};
void conflict_req_add_path(ConflictReq* r, const char* path);
void conflict_req_free(ConflictReq* r);
bool conflict_run(const ConflictReq* r, GitOpResult* out, Err* err);
