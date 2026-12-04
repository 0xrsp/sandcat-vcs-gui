#pragma once
// Branch operations (listing is git/refs.h): `git branch <name> <start>` / `git switch -c`, `git branch -m`,
// `git branch -d|-D`, remote branch deletion (`git push <remote> :refs/heads/<name>`), and `git switch` (branch,
// detached commit, new tracking branch from a remote branch) with GitHub Desktop's handling of uncommitted changes:
// refuse / leave them on the current branch (stash tagged GIT_STASH_MARKER<branch>, see stash.h) / bring them along.
#include "git/remote.h"

// `git branch -- <name> [<start>]`, or `git switch -c <name> [<start>]` when checkout. start null = HEAD.
// Existing name -> GF_EXISTS.
bool git_branch_create(const char* repo, const char* name, const char* start, bool checkout, GitOpResult* out, Err* err);
// `git branch -m -- <old> <new>`.
bool git_branch_rename(const char* repo, const char* old_name, const char* new_name, GitOpResult* out, Err* err);
// `git branch -d|-D -- <name>`. Unmerged without force -> GF_NOT_FULLY_MERGED.
bool git_branch_delete(const char* repo, const char* name, bool force, GitOpResult* out, Err* err);
// `git push --porcelain --progress -- <remote> :refs/heads/<name>` (git also drops refs/remotes/<remote>/<name>).
bool git_branch_delete_remote(const char* repo, const char* remote, const char* name, const GitNetOpts* net,
                              GitOpResult* out, Err* err);

enum GitSwitchKind : u8 {
    GSW_BRANCH,         // `git switch --no-guess <target>`: an existing local branch
    GSW_DETACH,         // `git switch --detach <target>`: any commit-ish
    GSW_TRACK,          // `git switch -c <new_name> --track <target>`: target = "<remote>/<branch>"
};

enum GitDirtyMode : u8 {
    GDM_REFUSE,         // uncommitted changes -> false, GF_DIRTY (nothing touched)
    GDM_LEAVE,          // stash them (incl. untracked) as GIT_STASH_MARKER<current branch>, then switch
    GDM_BRING,          // plain switch: git carries changes over, or fails with GF_LOCAL_CHANGES when they collide
};

struct GitSwitchOpts {
    const char* target;
    u8 kind;            // GitSwitchKind
    const char* new_name;   // GSW_TRACK: local branch name (null: the part after the first '/' of target)
    u8 dirty;           // GitDirtyMode
};

// outcome: GO_DONE, or GO_STASHED when GDM_LEAVE stashed changes first. If the switch fails after stashing, the
// stash is popped again so the working tree is as before.
bool git_switch(const char* repo, const GitSwitchOpts* o, GitOpResult* out, Err* err);

// Uncommitted changes (staged, unstaged or untracked; dirty submodule contents ignored)?
// `git status --porcelain -z --untracked-files=normal --ignore-submodules=dirty`. False on error too.
bool git_worktree_dirty(const char* repo);
