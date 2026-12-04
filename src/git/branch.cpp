#include "git/branch.h"
#include "git/git.h"
#include "git/stash.h"
#include <stdio.h>
#include <string.h>

namespace {

void set_ok(GitOpResult* out, u8 outcome) {
    if (out) *out = { GF_NONE, outcome };
}

bool bad_arg(const char* what, const char* s, GitOpResult* out, Err* err) {
    err_set(err, "invalid %s: '%s'", what, s ? s : "");
    if (out) *out = { GF_ERROR, GO_DONE };
    return false;
}

bool run_op(const char* repo, const char* const* args, u32 n, GitOpResult* out, Err* err) {
    ProcResult r;
    if (!git_simple(repo, args, n, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    set_ok(out, GO_DONE);
    return true;
}

// stdout of a git command, trimmed, into out; false on failure / empty / too long.
bool git_line(const char* repo, const char* const* args, u32 n, char* out, u32 cap) {
    ProcResult r;
    bool ok = git_simple(repo, args, n, &r);
    u32 len = ok ? r.out.count : 0;
    while (len && (r.out.data[len - 1] == '\n' || r.out.data[len - 1] == '\r')) --len;
    ok = ok && len && len < cap;
    if (ok) {
        memcpy(out, r.out.data, len);
        out[len] = 0;
    }
    proc_result_free(&r);
    return ok;
}

} // namespace

bool git_worktree_dirty(const char* repo) {
    const char* args[] = { "status", "--porcelain", "-z", "--untracked-files=normal", "--ignore-submodules=dirty" };
    ProcResult r;
    const bool ok = git_simple(repo, args, ARRAY_COUNT(args), &r);
    const bool dirty = ok && r.out.count > 0;
    proc_result_free(&r);
    return dirty;
}

bool git_branch_create(const char* repo, const char* name, const char* start, bool checkout, GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return bad_arg("branch name", name, out, err);
    if (start && !git_arg_ok(start)) return bad_arg("start point", start, out, err);
    const char* args[6];
    u32 n = 0;
    if (checkout) {
        args[n++] = "switch";
        args[n++] = "-c";
        args[n++] = name;
        if (start) {
            args[n++] = "--";
            args[n++] = start;
        }
    } else {
        args[n++] = "branch";
        args[n++] = "--";
        args[n++] = name;
        if (start) args[n++] = start;
    }
    return run_op(repo, args, n, out, err);
}

bool git_branch_rename(const char* repo, const char* old_name, const char* new_name, GitOpResult* out, Err* err) {
    if (!git_arg_ok(old_name)) return bad_arg("branch name", old_name, out, err);
    if (!git_arg_ok(new_name)) return bad_arg("branch name", new_name, out, err);
    const char* args[] = { "branch", "-m", "--", old_name, new_name };
    return run_op(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_branch_delete(const char* repo, const char* name, bool force, GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return bad_arg("branch name", name, out, err);
    const char* args[] = { "branch", force ? "-D" : "-d", "--", name };
    return run_op(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_branch_delete_remote(const char* repo, const char* remote, const char* name, const GitNetOpts* net,
                              GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return bad_arg("branch name", name, out, err);
    char spec[1024];
    snprintf(spec, sizeof(spec), ":refs/heads/%s", name);
    const char* specs[] = { spec };
    return git_push_refspecs(repo, remote, specs, 1, net, out, err);
}

bool git_switch(const char* repo, const GitSwitchOpts* o, GitOpResult* out, Err* err) {
    if (!git_arg_ok(o->target)) return bad_arg("switch target", o->target, out, err);
    char new_name[512];
    if (o->kind == GSW_TRACK) {
        const char* n = o->new_name;
        if (!n) {
            const char* slash = strchr(o->target, '/');
            n = slash ? slash + 1 : nullptr;
        }
        if (!git_arg_ok(n) || strlen(n) >= sizeof(new_name)) return bad_arg("branch name", n, out, err);
        strcpy_s(new_name, n);
    }

    bool stashed = false;
    char stash_sha[80] = {};
    if (o->dirty != GDM_BRING && git_worktree_dirty(repo)) {
        if (o->dirty == GDM_REFUSE) {
            err_set(err, "You have uncommitted changes. Commit, stash or discard them first, or choose to leave them "
                         "on this branch or bring them along.");
            if (out) *out = { GF_DIRTY, GO_DONE };
            return false;
        }
        // GDM_LEAVE: stash everything for the current branch.
        char branch[512] = {};
        const char* sym[] = { "symbolic-ref", "-q", "--short", "HEAD" };
        git_line(repo, sym, ARRAY_COUNT(sym), branch, sizeof(branch));
        char msg[600];
        snprintf(msg, sizeof(msg), "%s%s", GIT_STASH_MARKER, branch);
        GitStashPushOpts so = {};
        so.message = msg;
        so.include_untracked = true;
        GitOpResult sr = {};
        if (!git_stash_push(repo, &so, &sr, err)) {
            if (out) *out = { sr.fail, GO_DONE };
            return false;
        }
        if (sr.outcome != GO_NOTHING) {
            stashed = true;
            const char* rp[] = { "rev-parse", "--verify", "-q", "stash@{0}" };
            git_line(repo, rp, ARRAY_COUNT(rp), stash_sha, sizeof(stash_sha));
        }
    }

    const char* args[8];
    u32 n = 0;
    args[n++] = "switch";
    if (o->kind == GSW_DETACH) {
        args[n++] = "--detach";
    } else if (o->kind == GSW_TRACK) {
        args[n++] = "-c";
        args[n++] = new_name;
        args[n++] = "--track";
    } else {
        args[n++] = "--no-guess";
    }
    args[n++] = "--";
    args[n++] = o->target;
    ProcResult r;
    if (!git_simple(repo, args, n, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        if (stashed) {
            // Put the changes back where they were.
            GitOpResult pr = {};
            Err perr = {};
            if (!git_stash_pop(repo, 0, stash_sha[0] ? stash_sha : nullptr, &pr, &perr) && err) {
                const u32 len = (u32)strlen(err->msg);
                snprintf(err->msg + len, sizeof(err->msg) - len, "\nYour changes are kept in stash@{0}: %s", perr.msg);
            }
        }
        return false;
    }
    proc_result_free(&r);
    set_ok(out, stashed ? GO_STASHED : GO_DONE);
    return true;
}
