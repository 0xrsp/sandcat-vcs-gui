#include "git/merge.h"
#include "core/file.h"
#include "git/git.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

namespace {

const char* k_literal_env[] = { "GIT_LITERAL_PATHSPECS=1" };

bool has(const Vec<char>& v, const char* pat) { return v.data && strstr(v.data, pat); }

void set_ok(GitOpResult* out, u8 outcome) {
    if (out) *out = { GF_NONE, outcome };
}

bool bad_arg(const char* what, const char* s, GitOpResult* out, Err* err) {
    err_set(err, "invalid %s: '%s'", what, s ? s : "");
    if (out) *out = { GF_ERROR, GO_DONE };
    return false;
}

bool run(const char* repo, const char* const* args, u32 n, ProcResult* r, bool literal = false,
         const char* stdin_data = nullptr, u32 stdin_size = 0) {
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    if (literal) {
        g.env = k_literal_env;
        g.env_count = 1;
    }
    g.stdin_data = (const u8*)stdin_data;
    g.stdin_size = stdin_size;
    return git_run(&g, r);
}

// A failed run that stopped with conflicts is a state, not a failure. Frees r.
bool finish_failed(const char* repo, ProcResult* r, GitOpResult* out, Err* err) {
    if (r->started && !r->cancelled && !r->timed_out && git_fail_classify(r) == GF_ERROR && git_has_unmerged(repo)) {
        proc_result_free(r);
        set_ok(out, GO_CONFLICTS);
        return true;
    }
    git_op_fail(r, out, err);
    proc_result_free(r);
    return false;
}

bool simple_op(const char* repo, const char* const* args, u32 n, GitOpResult* out, Err* err) {
    ProcResult r;
    if (!run(repo, args, n, &r)) return finish_failed(repo, &r, out, err);
    proc_result_free(&r);
    set_ok(out, GO_DONE);
    return true;
}

u8 merge_outcome(const ProcResult* r) {
    if (has(r->out, "Already up to date") || has(r->out, "Already up-to-date")) return GO_UP_TO_DATE;
    if (has(r->out, "Fast-forward")) return GO_FAST_FORWARD;
    return GO_MERGED;
}

bool git_dir_has(const char* git_dir, const char* rel) {
    char p[2048];
    snprintf(p, sizeof(p), "%s/%s", git_dir, rel);
    wchar_t w[2048];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), p)) return false;
    return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

u8 resolve_op(const char* repo, u8 op) { return op == GSEQ_AUTO ? git_seq_in_progress(repo) : op; }

bool no_op(GitOpResult* out, Err* err) {
    err_set(err, "no merge, rebase, cherry-pick or revert is in progress");
    if (out) *out = { GF_ERROR, GO_DONE };
    return false;
}

} // namespace

bool git_has_unmerged(const char* repo) {
    const char* args[] = { "ls-files", "-u", "-z" };
    ProcResult r;
    const bool ok = git_simple(repo, args, ARRAY_COUNT(args), &r);
    const bool any = ok && r.out.count > 0;
    proc_result_free(&r);
    return any;
}

bool git_merge(const char* repo, const char* rev, GitOpResult* out, Err* err) {
    if (!git_arg_ok(rev)) return bad_arg("revision", rev, out, err);
    const char* args[] = { "merge", "--no-edit", "--", rev };
    ProcResult r;
    if (!run(repo, args, ARRAY_COUNT(args), &r)) return finish_failed(repo, &r, out, err);
    const u8 outcome = merge_outcome(&r);
    proc_result_free(&r);
    set_ok(out, outcome);
    return true;
}

bool git_merge_squash(const char* repo, const char* rev, GitOpResult* out, Err* err) {
    if (!git_arg_ok(rev)) return bad_arg("revision", rev, out, err);
    const char* args[] = { "merge", "--squash", "--", rev };
    ProcResult r;
    if (!run(repo, args, ARRAY_COUNT(args), &r)) return finish_failed(repo, &r, out, err);
    const u8 outcome = merge_outcome(&r) == GO_UP_TO_DATE ? GO_UP_TO_DATE : GO_MERGED;
    proc_result_free(&r);
    set_ok(out, outcome);
    return true;
}

bool git_merge_update_from_default(const char* repo, const char* remote, const char* default_branch, GitOpResult* out,
                                   Err* err) {
    if (!git_arg_ok(remote)) return bad_arg("remote", remote, out, err);
    if (!git_arg_ok(default_branch)) return bad_arg("branch", default_branch, out, err);
    char ref[1024];
    snprintf(ref, sizeof(ref), "refs/remotes/%s/%s", remote, default_branch);
    return git_merge(repo, ref, out, err);
}

bool git_rebase(const char* repo, const char* onto, GitOpResult* out, Err* err) {
    if (!git_arg_ok(onto)) return bad_arg("revision", onto, out, err);
    const char* args[] = { "rebase", "--", onto };
    ProcResult r;
    if (!run(repo, args, ARRAY_COUNT(args), &r)) return finish_failed(repo, &r, out, err);
    const bool same = has(r.out, "is up to date") || has(r.err, "is up to date");
    proc_result_free(&r);
    set_ok(out, same ? GO_UP_TO_DATE : GO_REBASED);
    return true;
}

bool git_cherry_pick(const char* repo, const char* const* shas, u32 count, bool record_origin, GitOpResult* out, Err* err) {
    if (!count) return bad_arg("commit list", "", out, err);
    Vec<const char*> a = {};
    vec_push(&a, (const char*)"cherry-pick");
    if (record_origin) vec_push(&a, (const char*)"-x");
    vec_push(&a, (const char*)"--");
    for (u32 i = 0; i < count; ++i) {
        if (!git_arg_ok(shas[i])) {
            vec_free(&a);
            return bad_arg("commit", shas[i], out, err);
        }
        vec_push(&a, shas[i]);
    }
    const bool ok = simple_op(repo, a.data, a.count, out, err);
    vec_free(&a);
    return ok;
}

bool git_revert(const char* repo, const char* sha, GitOpResult* out, Err* err) {
    if (!git_arg_ok(sha)) return bad_arg("commit", sha, out, err);
    // Merge commit? "<sha> <parent> <parent>..."
    const char* q[] = { "rev-list", "--parents", "-n", "1", sha, "--" };
    ProcResult r;
    if (!run(repo, q, ARRAY_COUNT(q), &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    u32 words = 0;
    for (const char* p = r.out.data; *p && *p != '\n'; ++p)
        if (*p != ' ' && (p == r.out.data || p[-1] == ' ')) ++words;
    proc_result_free(&r);
    const bool merge = words > 2;
    const char* args[] = { "revert", "--no-edit", "-m", "1", "--", sha };
    if (merge) return simple_op(repo, args, ARRAY_COUNT(args), out, err);
    const char* args1[] = { "revert", "--no-edit", "--", sha };
    return simple_op(repo, args1, ARRAY_COUNT(args1), out, err);
}

bool git_reset(const char* repo, u8 mode, const char* rev, Err* err) {
    if (!git_arg_ok(rev)) {
        err_set(err, "invalid revision: '%s'", rev ? rev : "");
        return false;
    }
    const char* m = mode == GRESET_SOFT ? "--soft" : mode == GRESET_HARD ? "--hard" : "--mixed";
    const char* args[] = { "reset", "-q", m, rev, "--" };
    ProcResult r;
    const bool ok = run(repo, args, ARRAY_COUNT(args), &r);
    if (!ok) git_err(err, &r);
    proc_result_free(&r);
    return ok;
}

u8 git_seq_in_progress(const char* repo) {
    const char* args[] = { "rev-parse", "--absolute-git-dir" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        proc_result_free(&r);
        return GSEQ_NONE;
    }
    char dir[1024];
    u32 len = r.out.count < sizeof(dir) ? r.out.count : 0;
    memcpy(dir, r.out.data, len);
    while (len && (dir[len - 1] == '\n' || dir[len - 1] == '\r')) --len;
    dir[len] = 0;
    proc_result_free(&r);
    if (!len) return GSEQ_NONE;
    if (git_dir_has(dir, "rebase-merge") || git_dir_has(dir, "rebase-apply")) return GSEQ_REBASE;
    if (git_dir_has(dir, "CHERRY_PICK_HEAD")) return GSEQ_CHERRY_PICK;
    if (git_dir_has(dir, "REVERT_HEAD")) return GSEQ_REVERT;
    if (git_dir_has(dir, "MERGE_HEAD")) return GSEQ_MERGE;
    // A multi-commit cherry-pick / revert stopped between picks keeps only the sequencer directory.
    // Its todo lines are "pick <sha> ..." or "revert <sha> ...".
    if (git_dir_has(dir, "sequencer/todo")) {
        char p[1100];
        snprintf(p, sizeof(p), "%s/sequencer/todo", dir);
        wchar_t w[1100];
        char head[8] = {};
        if (wide_from_utf8(w, ARRAY_COUNT(w), p)) {
            if (FILE* f = _wfopen(w, L"rb")) {
                fread(head, 1, sizeof(head) - 1, f);
                fclose(f);
            }
        }
        return strncmp(head, "revert", 6) == 0 ? GSEQ_REVERT : GSEQ_CHERRY_PICK;
    }
    return GSEQ_NONE;
}

const char* git_seq_name(u8 op) {
    static const char* names[] = { "auto", "merge", "rebase", "cherry-pick", "revert", "none" };
    return op < ARRAY_COUNT(names) ? names[op] : "?";
}

bool git_seq_continue(const char* repo, u8 op, GitOpResult* out, Err* err) {
    op = resolve_op(repo, op);
    if (op == GSEQ_NONE || op == GSEQ_AUTO) return no_op(out, err);
    if (git_has_unmerged(repo)) {
        err_set(err, "There are unresolved conflicts. Resolve them (or mark them resolved) before continuing.");
        if (out) *out = { GF_UNMERGED, GO_DONE };
        return false;
    }
    const char* merge_args[] = { "commit", "--no-edit" };
    const char* args[] = { git_seq_name(op), "--continue" };
    if (op == GSEQ_MERGE) return simple_op(repo, merge_args, ARRAY_COUNT(merge_args), out, err);
    return simple_op(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_seq_abort(const char* repo, u8 op, GitOpResult* out, Err* err) {
    op = resolve_op(repo, op);
    if (op == GSEQ_NONE || op == GSEQ_AUTO) return no_op(out, err);
    const char* args[] = { git_seq_name(op), "--abort" };
    ProcResult r;
    if (!run(repo, args, ARRAY_COUNT(args), &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    set_ok(out, GO_DONE);
    return true;
}

bool git_seq_skip(const char* repo, u8 op, GitOpResult* out, Err* err) {
    op = resolve_op(repo, op);
    if (op == GSEQ_NONE || op == GSEQ_AUTO) return no_op(out, err);
    if (op == GSEQ_MERGE) {
        err_set(err, "a merge can't be skipped: continue or abort it");
        if (out) *out = { GF_ERROR, GO_DONE };
        return false;
    }
    const char* args[] = { git_seq_name(op), "--skip" };
    return simple_op(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_conflict_take(const char* repo, const char* path, u8 side, Err* err) {
    if (!path || !path[0]) {
        err_set(err, "no path");
        return false;
    }
    // "<mode> <sha> <stage>\t<path>\0" per unmerged stage.
    const char* ls[] = { "ls-files", "-u", "-z", "--", path };
    ProcResult r;
    if (!run(repo, ls, ARRAY_COUNT(ls), &r, true)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    bool stage[4] = {};
    for (u32 i = 0; i < r.out.count;) {
        const char* rec = r.out.data + i;
        const u32 len = (u32)strnlen(rec, r.out.count - i);
        const char* tab = (const char*)memchr(rec, '\t', len);
        if (tab && tab - rec >= 2 && strcmp(tab + 1, path) == 0) {
            const char s = tab[-1];
            if (s >= '1' && s <= '3') stage[s - '0'] = true;
        }
        i += len + 1;
    }
    proc_result_free(&r);
    if (!stage[1] && !stage[2] && !stage[3]) {
        err_set(err, "'%s' is not in conflict", path);
        return false;
    }
    const bool present = side == GCS_OURS ? stage[2] : stage[3];
    if (!present) {
        const char* rm[] = { "rm", "-q", "--", path };
        const bool ok = run(repo, rm, ARRAY_COUNT(rm), &r, true);
        if (!ok) git_err(err, &r);
        proc_result_free(&r);
        return ok;
    }
    const char* co[] = { "checkout", side == GCS_OURS ? "--ours" : "--theirs", "--", path };
    if (!run(repo, co, ARRAY_COUNT(co), &r, true)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    const char* add[] = { "add", "--", path };
    const bool ok = run(repo, add, ARRAY_COUNT(add), &r, true);
    if (!ok) git_err(err, &r);
    proc_result_free(&r);
    return ok;
}

bool git_conflict_mark_resolved(const char* repo, const char* const* paths, u32 count, Err* err) {
    if (!count) return true;
    Vec<char> in = {};
    for (u32 i = 0; i < count; ++i) {
        const u32 len = paths[i] ? (u32)strlen(paths[i]) : 0;
        if (!len) continue;
        if (!vec_reserve(&in, in.count + len + 1)) {
            vec_free(&in);
            err_set(err, "out of memory");
            return false;
        }
        memcpy(in.data + in.count, paths[i], len + 1);
        in.count += len + 1;
    }
    const char* args[] = { "add", "-A", "--pathspec-from-file=-", "--pathspec-file-nul" };
    ProcResult r;
    const bool ok = run(repo, args, ARRAY_COUNT(args), &r, true, in.data, in.count);
    if (!ok) git_err(err, &r);
    proc_result_free(&r);
    vec_free(&in);
    return ok;
}
