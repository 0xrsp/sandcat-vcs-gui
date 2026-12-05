#include "git/worktree.h"
#include "git/progress.h"
#include "zc/str.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

namespace {

struct WtTok {
    const char* s;
    u32 len;
};

bool wt_key(WtTok f, const char* key, WtTok* value) {
    const u32 kl = (u32)strlen(key);
    if (f.len < kl || memcmp(f.s, key, kl) != 0) return false;
    if (f.len == kl) {
        *value = { f.s + kl, 0 };
        return true;
    }
    if (f.s[kl] != ' ') return false;
    *value = { f.s + kl + 1, f.len - kl - 1 };
    return true;
}

// A hex object id (sha1 / sha256); the all-zero id (unborn branch) does not count.
bool wt_sha_ok(WtTok t) {
    if (t.len != 40 && t.len != 64) return false;
    bool nonzero = false;
    for (u32 i = 0; i < t.len; ++i) {
        const char c = t.s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        if (c != '0') nonzero = true;
    }
    return nonzero;
}

// Line mode: git's C quoting ("a\"b\tc\303\251") undone into scratch; anything that isn't a well-formed quoted
// string is taken verbatim.
WtTok wt_unquote(WtTok t, Vec<char>* scratch) {
    if (t.len < 2 || t.s[0] != '"' || t.s[t.len - 1] != '"') return t;
    scratch->count = 0;
    if (!vec_reserve(scratch, t.len)) return t;
    u32 n = 0;
    for (u32 i = 1; i + 1 < t.len; ++i) {
        char c = t.s[i];
        if (c == '"') return t;
        if (c == '\\') {
            if (i + 2 >= t.len) return t;
            const char e = t.s[++i];
            switch (e) {
            case 'a': c = '\a'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'v': c = '\v'; break;
            case '"': case '\\': c = e; break;
            default: {
                if (e < '0' || e > '3' || i + 2 >= t.len - 1) return t;
                const char d1 = t.s[i + 1], d2 = t.s[i + 2];
                if (d1 < '0' || d1 > '7' || d2 < '0' || d2 > '7') return t;
                c = (char)((e - '0') * 64 + (d1 - '0') * 8 + (d2 - '0'));
                i += 2;
            }
            }
        }
        scratch->data[n++] = c;
    }
    return { scratch->data, n };
}

bool wt_text_ok(const char* s, bool allow_dash) {
    if (!s || !s[0] || (!allow_dash && s[0] == '-')) return false;
    for (; *s; ++s)
        if ((u8)*s < 0x20 || *s == 0x7F) return false;
    return true;
}

bool wt_run(const char* repo, const char* const* args, u32 n, GitOpResult* out, Err* err) {
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    ProcResult r;
    if (!git_run(&g, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    git_op_ok(out, GO_DONE);
    return true;
}

// Wide copy with '\\' -> '/' and trailing separators dropped; 0 when it doesn't convert / fit.
u32 wt_norm(const char* s, wchar_t* w, u32 cap) {
    u32 n = wide_from_utf8(w, cap, s);
    for (u32 i = 0; i < n; ++i)
        if (w[i] == L'\\') w[i] = L'/';
    while (n && w[n - 1] == L'/') --n;
    w[n] = 0;
    return n;
}

// 8.3 components ("C:/Users/ZZ_8MU~1/...", e.g. from %TEMP%) expanded the way git prints paths: the longest existing
// prefix goes through GetLongPathNameW (a deleted worktree folder still matches), the rest is kept. w is normalized
// as by wt_norm; unchanged when nothing expands.
u32 wt_long(wchar_t* w, u32 n, u32 cap) {
    if (!wcschr(w, L'~')) return n;
    wchar_t tmp[4096];
    u32 cut = n;
    while (cut > 2) {
        const wchar_t keep = w[cut];
        w[cut] = 0;
        const DWORD r = GetLongPathNameW(w, tmp, ARRAY_COUNT(tmp));
        w[cut] = keep;
        if (r && r < ARRAY_COUNT(tmp)) {
            const u32 rest = n - cut;
            if (r + rest >= cap) return n;
            memmove(w + r, w + cut, (rest + 1) * sizeof(wchar_t));
            memcpy(w, tmp, r * sizeof(wchar_t));
            n = r + rest;
            for (u32 i = 0; i < n; ++i)
                if (w[i] == L'\\') w[i] = L'/';
            while (n && w[n - 1] == L'/') --n;
            w[n] = 0;
            return n;
        }
        --cut;
        while (cut > 2 && w[cut] != L'/') --cut;
    }
    return n;
}

} // namespace

bool git_wt_list_parse(const char* data, u32 len, char sep, GitWtList* out, Err* err) {
    *out = {};
    git_text_add(&out->text, "", 0);
    Vec<char> scratch = {};
    GitWt cur = {};
    bool in_record = false, skipping = false, any_data = false;
    u32 record_index = 0, pos = 0;
    while (pos < len) {
        u32 e = pos;
        while (e < len && data[e] != sep) ++e;
        WtTok f = { data + pos, e - pos };
        pos = e + 1;
        if (sep == '\n' && f.len && f.s[f.len - 1] == '\r') --f.len;
        if (!f.len) {   // end of a record
            if (in_record && !vec_push(&out->items, cur)) {
                vec_free(&scratch);
                err_set(err, "out of memory");
                return false;
            }
            if (in_record || skipping) ++record_index;
            in_record = skipping = false;
            continue;
        }
        any_data = true;
        WtTok v;
        if (!in_record) {
            if (skipping) continue;
            if (!wt_key(f, "worktree", &v) || !v.len) {
                skipping = true;
                continue;
            }
            if (sep == '\n') v = wt_unquote(v, &scratch);
            cur = {};
            cur.path = git_text_add(&out->text, v.s, v.len);
            cur.is_main = record_index == 0;
            in_record = cur.path != 0;
            skipping = !in_record;
            continue;
        }
        if (wt_key(f, "HEAD", &v)) {
            cur.head = wt_sha_ok(v) ? git_text_add(&out->text, v.s, v.len) : 0;
        } else if (wt_key(f, "branch", &v)) {
            if (v.len > 11 && !memcmp(v.s, "refs/heads/", 11)) v = { v.s + 11, v.len - 11 };
            cur.branch = git_text_add(&out->text, v.s, v.len);
        } else if (wt_key(f, "bare", &v)) {
            cur.bare = true;
        } else if (wt_key(f, "detached", &v)) {
            cur.detached = true;
        } else if (wt_key(f, "locked", &v)) {
            if (sep == '\n') v = wt_unquote(v, &scratch);
            cur.locked = true;
            cur.lock_reason = git_text_add(&out->text, v.s, v.len);
        } else if (wt_key(f, "prunable", &v)) {
            if (sep == '\n') v = wt_unquote(v, &scratch);
            cur.prunable = true;
            cur.prune_reason = git_text_add(&out->text, v.s, v.len);
        }
    }
    // Output cut before the closing empty field: keep the last record.
    if (in_record && !vec_push(&out->items, cur)) {
        vec_free(&scratch);
        err_set(err, "out of memory");
        return false;
    }
    vec_free(&scratch);
    if (any_data && !out->items.count) {
        err_set(err, "git worktree list: no worktree in the output");
        return false;
    }
    return true;
}

bool git_wt_list(const char* repo, GitWtList* out, Err* err) {
    *out = {};
    const bool z = g_git.version[0] > 2 || (g_git.version[0] == 2 && g_git.version[1] >= 36);
    const char* args[] = { "worktree", "list", "--porcelain", "-z" };
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = z ? 4 : 3;
    g.max_stdout = 16u << 20;
    ProcResult r;
    if (!git_run(&g, &r)) {
        if (r.out_limited) err_set(err, "git worktree list: output too large");
        else git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = git_wt_list_parse(r.out.data, r.out.count, z ? '\0' : '\n', out, err);
    proc_result_free(&r);
    return ok;
}

void git_wt_list_free(GitWtList* l) {
    vec_free(&l->items);
    vec_free(&l->text);
}

bool git_wt_path_same(const char* a, const char* b) {
    if (!a || !b) return false;
    static constexpr u32 CAP = 4096;
    wchar_t wa[CAP], wb[CAP];
    const u32 na = wt_norm(a, wa, CAP), nb = wt_norm(b, wb, CAP);
    if ((!na && a[0]) || (!nb && b[0])) {   // too long / invalid UTF-8: exact bytes, separators and ASCII case folded
        for (;; ++a, ++b) {
            char ca = *a == '\\' ? '/' : *a, cb = *b == '\\' ? '/' : *b;
            if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
            if (ca != cb) return false;
            if (!ca) return true;
        }
    }
    if (CompareStringOrdinal(wa, (int)na, wb, (int)nb, TRUE) == CSTR_EQUAL) return true;
    const u32 la = wt_long(wa, na, CAP), lb = wt_long(wb, nb, CAP);
    return CompareStringOrdinal(wa, (int)la, wb, (int)lb, TRUE) == CSTR_EQUAL;
}

i32 git_wt_find(const GitWtList* l, const char* path) {
    for (u32 i = 0; i < l->items.count; ++i)
        if (git_wt_path_same(git_wt_str(l, l->items.data[i].path), path)) return (i32)i;
    return -1;
}

bool git_wt_add(const char* repo, const GitWtAddOpts* o, GitOpResult* out, Err* err) {
    if (!wt_text_ok(o->path, true)) return git_op_bad_arg("worktree path", o->path, out, err);
    const bool named = o->kind == GWA_BRANCH || o->kind == GWA_NEW_BRANCH;
    if (o->kind > GWA_DETACH) return git_op_bad_arg("worktree kind", "", out, err);
    if (named && !git_arg_ok(o->branch)) return git_op_bad_arg("branch name", o->branch, out, err);
    const char* start = o->kind == GWA_BRANCH ? nullptr : o->start;
    if (start && !git_arg_ok(start)) return git_op_bad_arg("revision", start, out, err);
    if (o->kind == GWA_BRANCH) {
        char ref[1100];
        const int rn = snprintf(ref, sizeof(ref), "refs/heads/%s", o->branch);
        if (rn <= 0 || (u32)rn >= sizeof(ref)) return git_op_bad_arg("branch name", o->branch, out, err);
        const char* check[] = { "rev-parse", "-q", "--verify", ref };
        ProcResult r;
        if (!git_simple(repo, check, ARRAY_COUNT(check), &r)) {
            if (r.started && r.exit_code == 1) {    // -q --verify: missing ref = exit 1 without a message
                err_set(err, "no local branch '%s'", o->branch);
                if (out) *out = { GF_ERROR, GO_DONE };
            } else {
                git_op_fail(&r, out, err);
            }
            proc_result_free(&r);
            return false;
        }
        proc_result_free(&r);
    }
    const char* args[8];
    u32 n = 0;
    args[n++] = "worktree";
    args[n++] = "add";
    if (o->kind == GWA_NEW_BRANCH) {
        args[n++] = "-b";
        args[n++] = o->branch;
    } else if (o->kind == GWA_DETACH) {
        args[n++] = "--detach";
    }
    args[n++] = "--";
    args[n++] = o->path;
    if (o->kind == GWA_BRANCH) args[n++] = o->branch;
    else if (start) args[n++] = start;
    return wt_run(repo, args, n, out, err);
}

bool git_wt_remove(const char* repo, const char* path, bool force, GitOpResult* out, Err* err) {
    if (!wt_text_ok(path, true)) return git_op_bad_arg("worktree path", path, out, err);
    const char* args[5];
    u32 n = 0;
    args[n++] = "worktree";
    args[n++] = "remove";
    if (force) args[n++] = "--force";
    args[n++] = "--";
    args[n++] = path;
    return wt_run(repo, args, n, out, err);
}

bool git_wt_prune(const char* repo, GitOpResult* out, Err* err) {
    const char* args[] = { "worktree", "prune" };
    return wt_run(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_wt_lock(const char* repo, const char* path, const char* reason, GitOpResult* out, Err* err) {
    if (!wt_text_ok(path, true)) return git_op_bad_arg("worktree path", path, out, err);
    char opt[1100];
    const char* args[5];
    u32 n = 0;
    args[n++] = "worktree";
    args[n++] = "lock";
    if (reason && reason[0]) {
        const int on = snprintf(opt, sizeof(opt), "--reason=%s", reason);
        if (!wt_text_ok(reason, true) || on <= 0 || (u32)on >= sizeof(opt)) return git_op_bad_arg("lock reason", reason, out, err);
        args[n++] = opt;
    }
    args[n++] = "--";
    args[n++] = path;
    return wt_run(repo, args, n, out, err);
}

bool git_wt_unlock(const char* repo, const char* path, GitOpResult* out, Err* err) {
    if (!wt_text_ok(path, true)) return git_op_bad_arg("worktree path", path, out, err);
    const char* args[] = { "worktree", "unlock", "--", path };
    return wt_run(repo, args, ARRAY_COUNT(args), out, err);
}

bool git_wt_move(const char* repo, const char* from, const char* to, GitOpResult* out, Err* err) {
    if (!wt_text_ok(from, true)) return git_op_bad_arg("worktree path", from, out, err);
    if (!wt_text_ok(to, true)) return git_op_bad_arg("worktree path", to, out, err);
    const char* args[] = { "worktree", "move", "--", from, to };
    return wt_run(repo, args, ARRAY_COUNT(args), out, err);
}
