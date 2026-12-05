#include "app/nav_logic.h"
#include "git/refs.h"
#include "git/stash.h"
#include "git/tag.h"
#include <stdio.h>
#include <string.h>

bool nav_stash_run(const NavStashReq* r, GitOpResult* out, Err* err) {
    *out = {};
    const char* sha = r->sha[0] ? r->sha : nullptr;
    switch (r->op) {
        case NAV_STASH_APPLY: return git_stash_apply(r->repo, r->index, sha, out, err);
        case NAV_STASH_POP: return git_stash_pop(r->repo, r->index, sha, out, err);
        case NAV_STASH_DROP: return git_stash_drop(r->repo, r->index, sha, out, err);
        default: err_set(err, "Unknown stash operation."); return false;
    }
}

bool nav_tag_push(const NavTagPushReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GitOpResult* out, Err* err) {
    GitRemoteAuth auth;
    GitNetOpts net;
    tb_net_opts(&r->net, &auth, &net, fn, user, cancel);
    *out = {};
    if (!r->remote[0]) {
        err_set(err, "This repository has no remote to push the tag to.");
        return false;
    }
    return git_tag_push(r->repo, r->remote, r->name, &net, out, err);
}

const char* nav_local_for_remote(const GitRefs* refs, const char* remote_branch) {
    for (u32 i = 0; i < refs->branches.count; ++i) {
        const GitBranch& b = refs->branches.data[i];
        if (!b.remote_branch && !strcmp(git_refs_str(refs, b.upstream_name), remote_branch)) return git_refs_str(refs, b.name);
    }
    const char* slash = strchr(remote_branch, '/');
    if (!slash) return "";
    const u32 i = git_refs_find(refs, slash + 1, false);
    return i == ~0u ? "" : git_refs_str(refs, refs->branches.data[i].name);
}

// ---- worktrees ----

const char* nav_branch_elsewhere(const GitRefs* refs, const GitBranch* b, const char* top) {
    if (!refs || !b || b->remote_branch) return "";
    const char* wt = git_refs_str(refs, b->worktree);
    return wt[0] && !(top && git_wt_path_same(wt, top)) ? wt : "";
}

bool nav_wt_run(const NavWtReq* r, GitOpResult* out, Err* err) {
    *out = {};
    switch (r->op) {
        case NAV_WT_ADD: {
            GitWtAddOpts o = {};
            o.path = r->path;
            o.kind = r->add_kind;
            o.branch = r->branch;
            o.start = r->start[0] ? r->start : nullptr;
            return git_wt_add(r->repo, &o, out, err);
        }
        case NAV_WT_REMOVE: return git_wt_remove(r->repo, r->path, r->force, out, err);
        case NAV_WT_PRUNE: return git_wt_prune(r->repo, out, err);
        case NAV_WT_LOCK: return git_wt_lock(r->repo, r->path, nullptr, out, err);
        case NAV_WT_UNLOCK: return git_wt_unlock(r->repo, r->path, out, err);
        default: err_set(err, "Unknown worktree operation."); return false;
    }
}

bool nav_wt_default_path(const char* main_top, const char* branch, char* out, u32 cap) {
    char top[1024], leaf[256], name[512];
    if (!cap || snprintf(top, sizeof(top), "%s", main_top ? main_top : "") >= (int)sizeof(top)) return false;
    out[0] = 0;
    tb_path_native(top);
    tb_path_leaf(top, leaf, sizeof(leaf));
    const size_t tn = strlen(top), ln = strlen(leaf);
    if (!ln || tn < ln + 2 || top[tn - ln - 1] != '\\') return false;  // no parent folder (a drive root)
    top[top[tn - ln - 2] == ':' ? tn - ln : tn - ln - 1] = 0;              // the parent; a drive root keeps its '\'
    // "<leaf>-<branch>" with what a folder name can't hold turned into '-'.
    if (snprintf(name, sizeof(name), "%s-%s", leaf, branch && branch[0] ? branch : "worktree") >= (int)sizeof(name)) return false;
    for (char* p = name; *p; ++p)
        if (strchr("<>:\"/\\|?*", *p) || (unsigned char)*p < 32) *p = '-';
    for (size_t n = strlen(name); n && (name[n - 1] == '.' || name[n - 1] == ' '); --n) name[n - 1] = 0;
    if (!tb_folder_name_valid(name)) return false;
    return tb_path_join(top, name, out, cap);
}
