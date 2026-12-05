#pragma once
// Task bodies of the navigation pane's context menus without ImGui (tests/test_nav_logic.cpp): stash apply / pop /
// drop of any stash, pushing a tag, and adding / removing / locking worktrees. Branch / tag / commit operations reuse
// toolbar_logic.h and history_logic.h.
#include "app/toolbar_logic.h"
#include "git/refs.h"
#include "git/worktree.h"

enum NavStashOp : u8 { NAV_STASH_APPLY, NAV_STASH_POP, NAV_STASH_DROP };

struct NavStashReq {
    char repo[1024];
    u8 op;                      // NavStashOp
    u32 index;                  // stash@{index}
    char sha[72];               // its sha when listed (guards against a changed stash list)
};
// GO_CONFLICTS (true) leaves unmerged files for the conflicts view; GF_LOCAL_CHANGES when changes are in the way.
bool nav_stash_run(const NavStashReq* r, GitOpResult* out, Err* err);

struct NavTagPushReq {
    char repo[1024];
    char remote[256];
    char name[256];
    TbNet net;
};
bool nav_tag_push(const NavTagPushReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GitOpResult* out, Err* err);

// Which branch a remote branch checks out as: the local branch tracking it, else a local branch of the same name
// ("" when none: a new tracking branch is created). `remote_branch` = "origin/x".
const char* nav_local_for_remote(const GitRefs* refs, const char* remote_branch);

// ---- worktrees (git/worktree.h) ----

// The other worktree that has local branch b checked out: its path, "" when none or when it is `top` (this
// worktree's root). git refuses to switch to or delete such a branch; the navigation opens that worktree instead.
const char* nav_branch_elsewhere(const GitRefs* refs, const GitBranch* b, const char* top);

enum NavWtOp : u8 { NAV_WT_ADD, NAV_WT_REMOVE, NAV_WT_PRUNE, NAV_WT_LOCK, NAV_WT_UNLOCK };

struct NavWtReq {
    char repo[1024];
    u8 op;                      // NavWtOp
    char path[1024];            // the worktree (add: the new folder, absolute)
    u8 add_kind;                // add: GitWtAddKind
    char branch[256];           // add: existing / new branch
    char start[256];            // add: start point of a new branch / detached HEAD ("" = HEAD)
    bool force;                 // remove: also when it has changes / untracked files
};
// remove of a worktree with changes without force: false, GF_LOCAL_CHANGES.
bool nav_wt_run(const NavWtReq* r, GitOpResult* out, Err* err);

// Where a new worktree for `branch` goes by default: next to the main worktree `main_top`, "<its folder>-<branch>"
// ('/' and other characters a folder can't have become '-'). False when it doesn't fit.
bool nav_wt_default_path(const char* main_top, const char* branch, char* out, u32 cap);
