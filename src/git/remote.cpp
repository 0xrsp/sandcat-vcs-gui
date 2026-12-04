#include "git/remote.h"
#include "core/file.h"
#include "git/git.h"
#include "git/merge.h"
#include "git/repo.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

namespace {

struct Args {
    const char* a[24];
    u32 n;
};

void add(Args* x, const char* s) {
    if (x->n < ARRAY_COUNT(x->a)) x->a[x->n++] = s;
}

// Runs a network git command with progress parsing, cancel, timeout and the credential override.
bool run_net(const char* cwd, const char* const* args, u32 n, u8 op, const GitNetOpts* net, ProcResult* r) {
    GitProgress prog;
    const bool want_progress = net && net->progress;
    git_progress_init(&prog, op, want_progress ? net->progress : nullptr, want_progress ? net->user : nullptr);
    GitRun g = {};
    g.cwd = cwd;
    g.args = args;
    g.arg_count = n;
    if (want_progress) {
        g.on_stderr = git_progress_on_stderr;
        g.user = &prog;
    }
    if (net) {
        g.cancel = net->cancel;
        g.timeout_ms = net->timeout_ms;
        if (net->auth && net->auth->cred_host && net->auth->cred_helper) {
            g.cred_host = net->auth->cred_host;
            g.cred_helper = net->auth->cred_helper;
        }
    }
    const bool ok = git_run(&g, r);
    if (ok && want_progress) net->progress(net->user, 1.0f, prog.text);
    return ok;
}

bool has(const Vec<char>& v, const char* pat) { return v.data && strstr(v.data, pat); }

// `git push --porcelain` prints "<flag>\t<from>:<to>\t<summary>" per ref; '=' = already up to date.
u8 push_outcome(const ProcResult* r) {
    bool any = false, all_same = true;
    for (const char* line = r->out.data ? r->out.data : ""; *line;) {
        const char* end = line;
        while (*end && *end != '\n') ++end;
        if (end - line >= 2 && line[1] == '\t') {
            any = true;
            if (line[0] != '=') all_same = false;
        }
        line = *end ? end + 1 : end;
    }
    return any && all_same ? GO_UP_TO_DATE : GO_DONE;
}

// ---- partial clone cleanup ----

// Absolute, normalized, `\\?\`-prefixed wide path (long paths); 0 on failure.
u32 long_path(const char* path8, wchar_t* out, u32 cap) {
    wchar_t w[MAX_PATH * 4], full[MAX_PATH * 4];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path8)) return 0;
    const DWORD n = GetFullPathNameW(w, ARRAY_COUNT(full), full, nullptr);
    if (!n || n >= ARRAY_COUNT(full)) return 0;
    int written;
    if (full[0] == L'\\' && full[1] == L'\\' && full[2] == L'?') written = _snwprintf_s(out, cap, _TRUNCATE, L"%s", full);
    else if (full[0] == L'\\' && full[1] == L'\\') written = _snwprintf_s(out, cap, _TRUNCATE, L"\\\\?\\UNC\\%s", full + 2);
    else written = _snwprintf_s(out, cap, _TRUNCATE, L"\\\\?\\%s", full);
    if (written <= 0) return 0;
    u32 len = (u32)written;
    while (len > 7 && out[len - 1] == L'\\') out[--len] = 0;
    return len;
}

bool dir_is_empty(const wchar_t* dir, u32 len) {
    wchar_t pat[MAX_PATH * 4 + 4];
    if (len + 3 >= ARRAY_COUNT(pat)) return false;
    memcpy(pat, dir, len * sizeof(wchar_t));
    wcscpy_s(pat + len, ARRAY_COUNT(pat) - len, L"\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return true;
    bool empty = true;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) empty = false;
    } while (empty && FindNextFileW(h, &fd));
    FindClose(h);
    return empty;
}

// Deletes the contents of `path` (a buffer of `cap` chars, path[len] = 0) and, when remove_self, the directory.
// Reparse points (junctions, symlinks) are removed, never followed. Read-only files (git's pack files) are
// made writable first.
void remove_tree(wchar_t* path, u32 len, u32 cap, bool remove_self, u32 depth) {
    if (depth > 512 || len + 3 >= cap) return;
    wcscpy_s(path + len, cap - len, L"\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(path, FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    path[len] = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            const u32 nl = (u32)wcslen(fd.cFileName);
            if (len + 1 + nl + 3 >= cap) continue;
            path[len] = L'\\';
            memcpy(path + len + 1, fd.cFileName, (nl + 1) * sizeof(wchar_t));
            const bool reparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            // SetFileAttributes follows a link: only plain entries are made writable.
            if (!reparse && (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (reparse) RemoveDirectoryW(path);
                else remove_tree(path, len + 1 + nl, cap, true, depth + 1);
            } else {
                DeleteFileW(path);
            }
            path[len] = 0;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (remove_self) RemoveDirectoryW(path);
}

// Removes what a failed clone left; retries while killed processes still hold files open.
void clone_cleanup(wchar_t* path, u32 len, u32 cap, bool remove_self) {
    const DWORD top = GetFileAttributesW(path);
    if (top != INVALID_FILE_ATTRIBUTES && (top & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (remove_self) RemoveDirectoryW(path);        // a link where git's folder was: never empty its target
        return;
    }
    for (u32 attempt = 0; attempt < 20; ++attempt) {
        remove_tree(path, len, cap, remove_self, 0);
        const DWORD a = GetFileAttributesW(path);
        if (remove_self ? a == INVALID_FILE_ATTRIBUTES : dir_is_empty(path, len)) return;
        Sleep(100);
    }
}

} // namespace

bool git_fetch(const char* repo, const GitFetchOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err) {
    if (o->remote && !o->all && !git_arg_ok(o->remote)) return git_op_bad_arg("remote", o->remote, out, err);
    Args a = {};
    add(&a, "fetch");
    add(&a, "--progress");
    if (o->prune) add(&a, "--prune");
    if (o->tags == GFT_ALL) add(&a, "--tags");
    if (o->tags == GFT_NONE) add(&a, "--no-tags");
    if (o->all) {
        add(&a, "--all");
    } else if (o->remote) {
        add(&a, "--");
        add(&a, o->remote);
    }
    ProcResult r;
    if (!run_net(repo, a.a, a.n, GPO_FETCH, net, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    git_op_ok(out, GO_DONE);
    return true;
}

bool git_pull(const char* repo, const GitPullOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err) {
    if (o->remote && !git_arg_ok(o->remote)) return git_op_bad_arg("remote", o->remote, out, err);
    if (o->branch && (!o->remote || !git_arg_ok(o->branch))) return git_op_bad_arg("branch", o->branch, out, err);
    Args a = {};
    add(&a, "pull");
    add(&a, "--progress");
    if (o->mode == GPULL_FF_ONLY) add(&a, "--ff-only");
    if (o->mode == GPULL_MERGE) add(&a, "--no-rebase");
    if (o->mode == GPULL_REBASE) add(&a, "--rebase");
    if (o->remote) {
        add(&a, "--");
        add(&a, o->remote);
        if (o->branch) add(&a, o->branch);
    }
    ProcResult r;
    const bool ok = run_net(repo, a.a, a.n, GPO_PULL, net, &r);
    if (!ok) {
        // Stopped with conflicts (merge or rebase): a state, not a failure.
        if (!r.cancelled && !r.timed_out && r.started && git_fail_classify(&r) == GF_ERROR && git_has_unmerged(repo)) {
            proc_result_free(&r);
            git_op_ok(out, GO_CONFLICTS);
            return true;
        }
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    u8 outcome = GO_MERGED;
    if (has(r.out, "Already up to date") || has(r.out, "Already up-to-date") || has(r.out, "is up to date")) outcome = GO_UP_TO_DATE;
    else if (has(r.err, "Successfully rebased")) outcome = GO_REBASED;
    else if (has(r.out, "Fast-forward")) outcome = GO_FAST_FORWARD;
    proc_result_free(&r);
    git_op_ok(out, outcome);
    return true;
}

bool git_push_refspecs(const char* repo, const char* remote, const char* const* refspecs, u32 count,
                       const GitNetOpts* net, GitOpResult* out, Err* err) {
    if (!git_arg_ok(remote)) return git_op_bad_arg("remote", remote, out, err);
    Vec<const char*> a = {};
    const char* head[] = { "push", "--porcelain", "--progress", "--", remote };
    for (const char* s : head) vec_push(&a, s);
    for (u32 i = 0; i < count; ++i) {
        if (!refspecs[i] || !refspecs[i][0] || refspecs[i][0] == '-') {
            vec_free(&a);
            return git_op_bad_arg("refspec", refspecs[i], out, err);
        }
        vec_push(&a, refspecs[i]);
    }
    ProcResult r;
    const bool ok = run_net(repo, a.data, a.count, GPO_PUSH, net, &r);
    vec_free(&a);
    if (!ok) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    const u8 outcome = push_outcome(&r);
    proc_result_free(&r);
    git_op_ok(out, outcome);
    return true;
}

bool git_push(const char* repo, const GitPushOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err) {
    if (!git_arg_ok(o->remote)) return git_op_bad_arg("remote", o->remote, out, err);
    char branch[512];
    if (o->branch) {
        if (!git_arg_ok(o->branch) || strlen(o->branch) >= sizeof(branch)) return git_op_bad_arg("branch", o->branch, out, err);
        strcpy_s(branch, o->branch);
    } else if (!git_head_branch(repo, branch, sizeof(branch))) {
        err_set(err, "HEAD is not on a branch: nothing to push");
        if (out) *out = { GF_ERROR, GO_DONE };
        return false;
    }
    const char* dst = o->remote_branch ? o->remote_branch : branch;
    if (!git_arg_ok(dst)) return git_op_bad_arg("remote branch", dst, out, err);
    if (o->lease_sha && !git_arg_ok(o->lease_sha)) return git_op_bad_arg("lease", o->lease_sha, out, err);
    char refspec[1100], lease[700];
    // A cut refspec / lease would push to (or lease on) another branch: refuse names that don't fit.
    const int rn = snprintf(refspec, sizeof(refspec), "refs/heads/%s:refs/heads/%s", branch, dst);
    if (rn <= 0 || (u32)rn >= sizeof(refspec)) return git_op_bad_arg("remote branch", dst, out, err);
    Args a = {};
    add(&a, "push");
    add(&a, "--porcelain");
    add(&a, "--progress");
    if (o->set_upstream) add(&a, "--set-upstream");
    if (o->follow_tags) add(&a, "--follow-tags");
    if (o->force_with_lease) {
        const int ln = o->lease_sha ? snprintf(lease, sizeof(lease), "--force-with-lease=refs/heads/%s:%s", dst, o->lease_sha)
                                    : snprintf(lease, sizeof(lease), "--force-with-lease=refs/heads/%s", dst);
        if (ln <= 0 || (u32)ln >= sizeof(lease)) return git_op_bad_arg("lease", o->lease_sha ? o->lease_sha : dst, out, err);
        add(&a, lease);
    }
    add(&a, "--");
    add(&a, o->remote);
    add(&a, refspec);
    ProcResult r;
    if (!run_net(repo, a.a, a.n, GPO_PUSH, net, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    const u8 outcome = push_outcome(&r);
    proc_result_free(&r);
    git_op_ok(out, outcome);
    return true;
}

bool git_clone(const GitCloneOpts* o, const GitNetOpts* net, GitOpResult* out, Err* err) {
    if (!git_url_ok(o->url)) return git_op_bad_arg("URL", o->url, out, err);
    if (!o->dir || !o->dir[0] || o->dir[0] == '-') return git_op_bad_arg("destination", o->dir, out, err);
    if (o->branch && !git_arg_ok(o->branch)) return git_op_bad_arg("branch", o->branch, out, err);
    wchar_t wdir[MAX_PATH * 4 + 16];
    const u32 wlen = long_path(o->dir, wdir, ARRAY_COUNT(wdir) - 8);
    if (!wlen) return git_op_bad_arg("destination", o->dir, out, err);
    const DWORD attrs = GetFileAttributesW(wdir);
    const DWORD attr_err = attrs == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
    // Only "not found" means git will create it (and the cleanup may remove it); access denied & co count as existing.
    const bool existed = attrs != INVALID_FILE_ATTRIBUTES || (attr_err != ERROR_FILE_NOT_FOUND && attr_err != ERROR_PATH_NOT_FOUND);
    const bool was_empty_dir = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
                               !(attrs & FILE_ATTRIBUTE_REPARSE_POINT) && dir_is_empty(wdir, wlen);
    Args a = {};
    // A pasted URL's submodules (--recurse-submodules) are untrusted: never the command-running ext transport, even
    // where the user's config allows it.
    add(&a, "-c");
    add(&a, "protocol.ext.allow=never");
    add(&a, "clone");
    add(&a, "--progress");
    if (o->branch) {
        add(&a, "--branch");
        add(&a, o->branch);
    }
    if (o->recurse_submodules) add(&a, "--recurse-submodules");
    add(&a, "--");
    add(&a, o->url);
    add(&a, o->dir);
    ProcResult r;
    if (!run_net(nullptr, a.a, a.n, GPO_CLONE, net, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        // Never touch a destination that had contents before (git refuses those anyway).
        if (!existed) clone_cleanup(wdir, wlen, ARRAY_COUNT(wdir), true);
        else if (was_empty_dir) clone_cleanup(wdir, wlen, ARRAY_COUNT(wdir), false);
        return false;
    }
    proc_result_free(&r);
    git_op_ok(out, GO_DONE);
    return true;
}

static bool remote_cmd(const char* repo, const char* const* args, u32 n, GitOpResult* out, Err* err) {
    ProcResult r;
    if (!git_simple(repo, args, n, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    git_op_ok(out, GO_DONE);
    return true;
}

bool git_remote_add(const char* repo, const char* name, const char* url, GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return git_op_bad_arg("remote name", name, out, err);
    if (!git_url_ok(url)) return git_op_bad_arg("URL", url, out, err);
    const char* args[] = { "remote", "add", "--", name, url };
    return remote_cmd(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_remote_remove(const char* repo, const char* name, GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return git_op_bad_arg("remote name", name, out, err);
    const char* args[] = { "remote", "remove", "--", name };
    return remote_cmd(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_remote_rename(const char* repo, const char* old_name, const char* new_name, GitOpResult* out, Err* err) {
    if (!git_arg_ok(old_name)) return git_op_bad_arg("remote name", old_name, out, err);
    if (!git_arg_ok(new_name)) return git_op_bad_arg("remote name", new_name, out, err);
    const char* args[] = { "remote", "rename", "--", old_name, new_name };
    return remote_cmd(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_remote_set_url(const char* repo, const char* name, const char* url, bool push_url, GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return git_op_bad_arg("remote name", name, out, err);
    if (!git_url_ok(url)) return git_op_bad_arg("URL", url, out, err);
    Args a = {};
    add(&a, "remote");
    add(&a, "set-url");
    if (push_url) add(&a, "--push");
    add(&a, "--");
    add(&a, name);
    add(&a, url);
    return remote_cmd(repo, a.a, a.n, out, err);
}
