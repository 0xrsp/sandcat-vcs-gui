#include "app/nav_logic.h"
#include "git/refs.h"
#include "git/stash.h"
#include "git/tag.h"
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
