#pragma once
// Linked worktrees (`git worktree`): list (`git worktree list --porcelain`, with -z from git 2.36 on, line mode
// before), add (existing branch / new branch / detached), remove, prune, lock / unlock, move. Every path goes after
// `--` (all these subcommands are parse_options-based) as its own argument.
// Prefix git_wt_ / GitWt: the git_worktree_* functions elsewhere (git/index.h, diff.h, branch.h) mean "the files of
// the working tree", not this.
// A branch checked out in another worktree makes `worktree add`, `switch` and `branch -d` fail with GF_IN_WORKTREE
// (git/git.h); `worktree remove` of a worktree with changes fails with GF_LOCAL_CHANGES.
#include "git/repo.h"

struct GitWt {
    u32 path;           // absolute path as git prints it ('/' separators)
    u32 head;           // HEAD sha; "" for bare / unborn
    u32 branch;         // short branch name "main" (from "branch refs/heads/main"); "" when detached / bare
    u32 lock_reason;    // "" when none given
    u32 prune_reason;   // "" when none given
    bool is_main;       // the first record (the main worktree)
    bool bare;
    bool detached;
    bool locked;
    bool prunable;
};
struct GitWtList {
    Vec<GitWt> items;   // in git's order: main first
    Vec<char> text;
};
inline const char* git_wt_str(const GitWtList* l, u32 off) { return git_text_get(&l->text, off); }

// `git worktree list --porcelain` (with -z when git >= 2.36: g_git.version; else line mode).
bool git_wt_list(const char* repo, GitWtList* out, Err* err);
// Parses porcelain output; sep = '\0' (-z) or '\n' ("\r\n" accepted). Records are separated by an empty line / field;
// a record starts with "worktree <path>", unknown keys are ignored. Line mode: a value in double quotes is C-unquoted
// (git >= 2.36 quotes paths / reasons with '"', '\\' or control characters there; -z output is never quoted).
// Bounds-checked; malformed records (not starting with "worktree ", empty path) are skipped, a HEAD that isn't a hex
// object id (or the all-zero id of an unborn branch) reads as "". is_main is set only on git's first record, so a
// garbage first record leaves no item marked main. Returns false (err set) only when the input has non-separator
// bytes yet yields no record; empty input is an empty list.
bool git_wt_list_parse(const char* data, u32 len, char sep, GitWtList* out, Err* err);
void git_wt_list_free(GitWtList* l);
// Index of the worktree at `path` (case-insensitive, '/' and '\\' equal, trailing separator ignored, 8.3 short
// components such as %TEMP%'s "ZZ_8MU~1" expanded as far as the path exists; links are not resolved), or -1.
i32 git_wt_find(const GitWtList* l, const char* path);
// Same comparison as git_wt_find, exposed for the GUI (branch rows compare GitBranch.worktree with the current toplevel).
bool git_wt_path_same(const char* a, const char* b);

enum GitWtAddKind : u8 {
    GWA_BRANCH,         // `git worktree add -- <path> <branch>`: check out an existing local branch
    GWA_NEW_BRANCH,     // `git worktree add -b <branch> -- <path> [<start>]`
    GWA_DETACH,         // `git worktree add --detach -- <path> [<start>]`
};
struct GitWtAddOpts {
    const char* path;   // absolute; must not exist or be an empty folder (git's rule)
    u8 kind;            // GitWtAddKind
    const char* branch; // GWA_BRANCH / GWA_NEW_BRANCH
    const char* start;  // GWA_NEW_BRANCH / GWA_DETACH: commit-ish, null = HEAD
};
// Branch already checked out in another worktree -> GF_IN_WORKTREE; new branch name taken / path not empty ->
// GF_EXISTS. GWA_BRANCH checks first that refs/heads/<branch> exists (`git rev-parse -q --verify`; else GF_ERROR "no
// local branch"): git would otherwise detach at a tag / commit of that name or create a branch from a remote one.
// Paths and the lock reason are refused when empty or with control characters; names / commit-ish by git_arg_ok.
bool git_wt_add(const char* repo, const GitWtAddOpts* o, GitOpResult* out, Err* err);
// `git worktree remove [--force] -- <path>`. Changes in it without force -> GF_LOCAL_CHANGES. A locked worktree fails
// either way (GF_ERROR, "cannot remove a locked working tree"): unlock first.
bool git_wt_remove(const char* repo, const char* path, bool force, GitOpResult* out, Err* err);
bool git_wt_prune(const char* repo, GitOpResult* out, Err* err);                     // `git worktree prune`
// `git worktree lock [--reason <reason>] -- <path>`; reason may be null / "". Already locked -> GF_ERROR.
bool git_wt_lock(const char* repo, const char* path, const char* reason, GitOpResult* out, Err* err);
// `git worktree unlock -- <path>`. Not locked -> GF_ERROR.
bool git_wt_unlock(const char* repo, const char* path, GitOpResult* out, Err* err);
// `git worktree move -- <from> <to>`. Locked / main worktree -> GF_ERROR.
bool git_wt_move(const char* repo, const char* from, const char* to, GitOpResult* out, Err* err);
