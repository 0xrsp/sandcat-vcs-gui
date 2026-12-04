#include "git/stash.h"
#include "git/git.h"
#include "git/merge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

const char* k_literal_env[] = { "GIT_LITERAL_PATHSPECS=1" };

bool has(const Vec<char>& v, const char* pat) { return v.data && strstr(v.data, pat); }

void set_ok(GitOpResult* out, u8 outcome) {
    if (out) *out = { GF_NONE, outcome };
}

// Appends len bytes + NUL to text; returns the offset (0 = "" for an empty string, or on out of memory).
u32 put_str(Vec<char>* text, const char* s, u32 len) {
    if (!text->count) vec_push(text, '\0');
    if (!len || !vec_reserve(text, text->count + len + 1)) return 0;
    const u32 off = text->count;
    memcpy(text->data + off, s, len);
    text->data[off + len] = 0;
    text->count += len + 1;
    return off;
}

bool starts(const char* s, u32 len, const char* p) {
    const u32 n = (u32)strlen(p);
    return len >= n && memcmp(s, p, n) == 0;
}

// rev-parse --verify -q <rev> into out (trimmed); false when it doesn't resolve.
bool rev_parse(const char* repo, const char* rev, char* out, u32 cap) {
    const char* args[] = { "rev-parse", "--verify", "-q", rev };
    ProcResult r;
    bool ok = git_simple(repo, args, ARRAY_COUNT(args), &r);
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

// "stash@{N}" for index, after checking it still is expect_sha (when given).
bool stash_ref(const char* repo, u32 index, const char* expect_sha, char* ref, u32 cap, GitOpResult* out, Err* err) {
    snprintf(ref, cap, "stash@{%u}", index);
    if (!expect_sha) return true;
    char sha[80];
    const u32 n = (u32)strlen(expect_sha);
    if (n < 7 || !rev_parse(repo, ref, sha, sizeof(sha)) || strncmp(sha, expect_sha, n) != 0) {
        err_set(err, "The stash list changed: %s is no longer the expected entry. Refresh and try again.", ref);
        if (out) *out = { GF_ERROR, GO_DONE };
        return false;
    }
    return true;
}

bool stash_op(const char* repo, const char* verb, u32 index, const char* expect_sha, GitOpResult* out, Err* err) {
    char ref[32];
    if (!stash_ref(repo, index, expect_sha, ref, sizeof(ref), out, err)) return false;
    const char* args[] = { "stash", verb, "-q", ref };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        // Conflicts while applying: a state; pop keeps the entry.
        if (r.started && !r.cancelled && git_fail_classify(&r) == GF_ERROR && git_has_unmerged(repo)) {
            proc_result_free(&r);
            set_ok(out, GO_CONFLICTS);
            return true;
        }
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    set_ok(out, GO_DONE);
    return true;
}

} // namespace

bool git_stash_list(const char* repo, GitStashList* out, Err* err) {
    *out = {};
    put_str(&out->text, "", 0);
    const char* args[] = { "stash", "list", "-z", "--format=%H%x1e%gd%x1e%ct%x1e%gs" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const char* data = r.out.data;
    const u32 size = r.out.count;
    for (u32 i = 0; i < size;) {
        const char* rec = data + i;
        const u32 len = (u32)strnlen(rec, size - i);
        i += len + 1;
        // sha \x1e stash@{N} \x1e time \x1e subject (the subject is the rest of the record)
        u32 sep[3], found = 0;
        for (u32 k = 0; k < len && found < 3; ++k)
            if (rec[k] == 0x1e) sep[found++] = k;
        if (found < 3) continue;
        const char* f[4] = { rec, rec + sep[0] + 1, rec + sep[1] + 1, rec + sep[2] + 1 };
        const u32 fl[4] = { sep[0], sep[1] - sep[0] - 1, sep[2] - sep[1] - 1, len - sep[2] - 1 };
        if (fl[0] < 7 || !starts(f[1], fl[1], "stash@{")) continue;
        GitStashEntry e = {};
        e.index = (u32)strtoul(f[1] + 7, nullptr, 10);
        e.sha = put_str(&out->text, f[0], fl[0]);
        e.time = _strtoi64(f[2], nullptr, 10);
        const char* s = f[3];
        u32 sl = fl[3];
        u32 p = starts(s, sl, "WIP on ") ? 7 : starts(s, sl, "On ") ? 3 : 0;
        if (p) {
            u32 c = p;
            while (c + 1 < sl && !(s[c] == ':' && s[c + 1] == ' ')) ++c;
            if (c + 1 < sl) {
                e.branch = put_str(&out->text, s + p, c - p);
                s += c + 2;
                sl -= c + 2;
            }
        }
        e.message = put_str(&out->text, s, sl);
        const u32 ml = (u32)strlen(GIT_STASH_MARKER);
        if (starts(s, sl, GIT_STASH_MARKER)) {
            e.ours = true;
            e.our_branch = put_str(&out->text, s + ml, sl - ml);
        }
        if (!vec_push(&out->entries, e)) break;
    }
    proc_result_free(&r);
    return true;
}

void git_stash_list_free(GitStashList* l) {
    vec_free(&l->entries);
    vec_free(&l->text);
}

i32 git_stash_find_ours(const GitStashList* l, const char* branch) {
    if (!branch) return -1;
    for (u32 i = 0; i < l->entries.count; ++i) {
        const GitStashEntry& e = l->entries.data[i];
        if (e.ours && strcmp(git_stash_str(l, e.our_branch), branch) == 0) return (i32)i;
    }
    return -1;
}

bool git_stash_push(const char* repo, const GitStashPushOpts* o, GitOpResult* out, Err* err) {
    const char* args[8];
    u32 n = 0;
    args[n++] = "stash";
    args[n++] = "push";
    if (o->include_untracked) args[n++] = "--include-untracked";
    if (o->message && o->message[0]) {
        args[n++] = "--message";
        args[n++] = o->message;
    }
    Vec<char> in = {};
    if (o->path_count) {
        args[n++] = "--pathspec-from-file=-";
        args[n++] = "--pathspec-file-nul";
        for (u32 i = 0; i < o->path_count; ++i) {
            const u32 len = o->paths[i] ? (u32)strlen(o->paths[i]) : 0;
            if (!len || !vec_reserve(&in, in.count + len + 1)) continue;
            memcpy(in.data + in.count, o->paths[i], len + 1);
            in.count += len + 1;
        }
    }
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    if (o->path_count) {
        g.env = k_literal_env;
        g.env_count = 1;
        g.stdin_data = (const u8*)in.data;
        g.stdin_size = in.count;
    }
    ProcResult r;
    const bool ok = git_run(&g, &r);
    vec_free(&in);
    if (!ok) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    const bool nothing = has(r.out, "No local changes to save") || has(r.err, "No local changes to save");
    proc_result_free(&r);
    set_ok(out, nothing ? GO_NOTHING : GO_DONE);
    return true;
}

bool git_stash_pop(const char* repo, u32 index, const char* expect_sha, GitOpResult* out, Err* err) {
    return stash_op(repo, "pop", index, expect_sha, out, err);
}

bool git_stash_apply(const char* repo, u32 index, const char* expect_sha, GitOpResult* out, Err* err) {
    return stash_op(repo, "apply", index, expect_sha, out, err);
}

bool git_stash_drop(const char* repo, u32 index, const char* expect_sha, GitOpResult* out, Err* err) {
    return stash_op(repo, "drop", index, expect_sha, out, err);
}

bool git_stash_files(const char* repo, u32 index, GitStashFiles* out, Err* err) {
    *out = {};
    put_str(&out->text, "", 0);
    char ref[32], parent[100], uref[100];
    snprintf(ref, sizeof(ref), "stash@{%u}", index);
    if (!rev_parse(repo, ref, out->sha, sizeof(out->sha))) {
        err_set(err, "%s does not exist", ref);
        return false;
    }
    snprintf(parent, sizeof(parent), "%s^1", out->sha);
    snprintf(uref, sizeof(uref), "%s^3", out->sha);
    if (!rev_parse(repo, uref, out->untracked_sha, sizeof(out->untracked_sha))) out->untracked_sha[0] = 0;

    // Tracked: "<status>\0<path>\0" or "R<score>\0<old>\0<new>\0".
    const char* diff[] = { "diff-tree", "-r", "-z", "--name-status", "-M", "--no-ext-diff", parent, out->sha };
    ProcResult r;
    if (!git_simple(repo, diff, ARRAY_COUNT(diff), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const char* d = r.out.data;
    const u32 size = r.out.count;
    for (u32 i = 0; i < size;) {
        const char* st = d + i;
        const u32 sl = (u32)strnlen(st, size - i);
        i += sl + 1;
        if (!sl || i >= size) break;
        const char* p1 = d + i;
        const u32 l1 = (u32)strnlen(p1, size - i);
        i += l1 + 1;
        GitStashFile f = {};
        f.status = st[0];
        f.path = f.old_path = put_str(&out->text, p1, l1);
        if (st[0] == 'R' || st[0] == 'C') {
            if (i >= size) break;
            const char* p2 = d + i;
            const u32 l2 = (u32)strnlen(p2, size - i);
            i += l2 + 1;
            f.path = put_str(&out->text, p2, l2);
        }
        vec_push(&out->files, f);
    }
    proc_result_free(&r);

    if (out->untracked_sha[0]) {
        const char* ls[] = { "ls-tree", "-r", "-z", "--name-only", out->untracked_sha };
        if (!git_simple(repo, ls, ARRAY_COUNT(ls), &r)) {
            git_err(err, &r);
            proc_result_free(&r);
            return false;
        }
        for (u32 i = 0; i < r.out.count;) {
            const char* p = r.out.data + i;
            const u32 l = (u32)strnlen(p, r.out.count - i);
            i += l + 1;
            if (!l) continue;
            GitStashFile f = {};
            f.status = 'A';
            f.untracked = true;
            f.path = f.old_path = put_str(&out->text, p, l);
            vec_push(&out->files, f);
        }
        proc_result_free(&r);
    }
    return true;
}

void git_stash_files_free(GitStashFiles* f) {
    vec_free(&f->files);
    vec_free(&f->text);
}
