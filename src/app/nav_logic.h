#pragma once
// Task bodies of the navigation pane's context menus without ImGui (tests/test_nav_logic.cpp): stash apply / pop /
// drop of any stash and pushing a tag. Branch / tag / commit operations reuse toolbar_logic.h and history_logic.h.
#include "app/toolbar_logic.h"
#include "git/refs.h"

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
