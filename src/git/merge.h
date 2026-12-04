#pragma once
// The merge family and history moves: `git merge --no-edit` / `--squash`, `git rebase`, `git cherry-pick`,
// `git revert --no-edit`, `git reset --soft|--mixed|--hard`, their `--continue` / `--abort` / `--skip`, and conflict
// helpers (`git checkout --ours|--theirs -- <path>` + `git add`, `git rm` for delete conflicts, `git add -A` to mark
// resolved). Stopping with conflicts is a state (GitOpResult.outcome = GO_CONFLICTS, return true), not a failure.
// Paths are taken literally (GIT_LITERAL_PATHSPECS=1): no pathspec magic from file names.
#include "git/progress.h"

// `git merge --no-edit -- <rev>`. outcome: GO_UP_TO_DATE / GO_FAST_FORWARD / GO_MERGED / GO_CONFLICTS.
bool git_merge(const char* repo, const char* rev, GitOpResult* out, Err* err);
// `git merge --squash -- <rev>`: the result is staged, HEAD unchanged; the caller commits (git prepared
// .git/SQUASH_MSG). outcome: GO_UP_TO_DATE / GO_MERGED / GO_CONFLICTS.
bool git_merge_squash(const char* repo, const char* rev, GitOpResult* out, Err* err);
// "Update from default branch": merges refs/remotes/<remote>/<branch> into the current branch (no fetch).
bool git_merge_update_from_default(const char* repo, const char* remote, const char* default_branch, GitOpResult* out,
                                   Err* err);
// `git rebase -- <onto>`. outcome: GO_UP_TO_DATE / GO_REBASED / GO_CONFLICTS. Dirty tree -> GF_LOCAL_CHANGES.
bool git_rebase(const char* repo, const char* onto, GitOpResult* out, Err* err);
// `git cherry-pick [-x] -- <sha>...` (applied in the given order). outcome GO_DONE / GO_CONFLICTS; a pick that
// becomes empty fails with GF_EMPTY and leaves the cherry-pick in progress (skip or abort).
bool git_cherry_pick(const char* repo, const char* const* shas, u32 count, bool record_origin, GitOpResult* out, Err* err);
// `git revert --no-edit [-m 1] -- <sha>` (-m 1 added for merge commits). outcome GO_DONE / GO_CONFLICTS.
bool git_revert(const char* repo, const char* sha, GitOpResult* out, Err* err);

enum GitResetMode : u8 { GRESET_SOFT, GRESET_MIXED, GRESET_HARD };
// `git reset -q --soft|--mixed|--hard <rev> --`.
bool git_reset(const char* repo, u8 mode, const char* rev, Err* err);

// GSEQ_AM: `git am` (rebase-apply/applying): `git am --continue` / `--skip` / `--abort`.
enum GitSeqOp : u8 { GSEQ_AUTO, GSEQ_MERGE, GSEQ_REBASE, GSEQ_CHERRY_PICK, GSEQ_REVERT, GSEQ_NONE, GSEQ_AM };
// Which operation is in progress, from the files in the git dir (rebase-merge/ rebase-apply/ CHERRY_PICK_HEAD
// REVERT_HEAD MERGE_HEAD); GSEQ_NONE when none.
u8 git_seq_in_progress(const char* repo);
const char* git_seq_name(u8 op);
// Continue the operation (GSEQ_AUTO: the one in progress). merge: `git commit --no-edit`; others:
// `git <op> --continue`. Unresolved files -> GF_UNMERGED; new conflicts -> outcome GO_CONFLICTS.
bool git_seq_continue(const char* repo, u8 op, GitOpResult* out, Err* err);
// `git <op> --abort` (merge: `git merge --abort`).
bool git_seq_abort(const char* repo, u8 op, GitOpResult* out, Err* err);
// `git <op> --skip` (rebase / cherry-pick / revert; not merge). outcome GO_DONE / GO_CONFLICTS.
bool git_seq_skip(const char* repo, u8 op, GitOpResult* out, Err* err);

enum GitConflictSide : u8 { GCS_OURS, GCS_THEIRS };
// Resolves one conflicted path with one side's version: `git checkout --ours|--theirs -- <path>` + `git add`; when
// that side deleted the file: `git rm`. (During a rebase, "ours" is the branch being rebased onto, "theirs" the
// commit being replayed: git's meaning.) Fails when the path is not conflicted.
bool git_conflict_take(const char* repo, const char* path, u8 side, Err* err);
// Marks paths resolved as they are in the working tree: `git add -A --pathspec-from-file=- --pathspec-file-nul`
// (a deleted file stages the deletion).
bool git_conflict_mark_resolved(const char* repo, const char* const* paths, u32 count, Err* err);
// True when the index has unmerged entries (`git ls-files -u -z` non-empty).
bool git_has_unmerged(const char* repo);
