#include "git/log.h"
#include "core/hashkey.h"
#include "zc/hashmap.h"
#include "zc/sort.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Field order: the fixed-shape fields first (sha, parents, raw dates, decorations can't contain 0x1E), the free text
// last; the final field (%b or %B) takes everything after the 10th separator.
static const char LOG_FORMAT_LIST[] = "--format=%H%x1e%P%x1e%ad%x1e%cd%x1e%D%x1e%an%x1e%ae%x1e%cn%x1e%ce%x1e%s%x1e%b";
static const char LOG_FORMAT_FULL[] = "--format=%H%x1e%P%x1e%ad%x1e%cd%x1e%D%x1e%an%x1e%ae%x1e%cn%x1e%ce%x1e%s%x1e%B";
enum { LF_SHA, LF_PARENTS, LF_ADATE, LF_CDATE, LF_REFS, LF_AN, LF_AE, LF_CN, LF_CE, LF_SUBJECT, LF_LAST, LF_COUNT };

void git_log_free(GitLog* l) {
    vec_free(&l->commits);
    vec_free(&l->parents);
    vec_free(&l->refs);
    vec_free(&l->text);
    l->truncated = false;
}

namespace {

struct LgTok {
    const char* s;
    u32 len;
};

bool lg_is_hex(const char* s, u32 len) {
    if (len < 4 || len > 64) return false;
    for (u32 i = 0; i < len; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool lg_prefix(const char* s, u32 len, const char* p) {
    const u32 pl = (u32)strlen(p);
    return len >= pl && !memcmp(s, p, pl);
}

// "1767225600 +0100" -> time, tz minutes
bool parse_raw_date(LgTok t, i64* time, i32* tz) {
    u32 i = 0;
    i64 v = 0;
    bool neg = false;
    if (i < t.len && t.s[i] == '-') { neg = true; ++i; }
    const u32 b = i;
    while (i < t.len && t.s[i] >= '0' && t.s[i] <= '9' && i - b < 18) v = v * 10 + (t.s[i++] - '0');
    if (i == b) return false;
    *time = neg ? -v : v;
    *tz = 0;
    if (i + 6 == t.len && t.s[i] == ' ' && (t.s[i + 1] == '+' || t.s[i + 1] == '-')) {
        const char* z = t.s + i + 2;
        for (u32 k = 0; k < 4; ++k)
            if (z[k] < '0' || z[k] > '9') return true;
        const i32 m = ((z[0] - '0') * 10 + (z[1] - '0')) * 60 + (z[2] - '0') * 10 + (z[3] - '0');
        *tz = t.s[i + 1] == '-' ? -m : m;
    }
    return true;
}

void trim_end(LgTok* t) {
    while (t->len && (t->s[t->len - 1] == '\n' || t->s[t->len - 1] == '\r' || t->s[t->len - 1] == ' ')) --t->len;
}

// %b from %B: what follows the first paragraph (subject lines up to the first blank line), leading blank lines skipped.
LgTok body_of_message(LgTok m) {
    u32 i = 0;
    while (i < m.len) {
        u32 e = i;
        while (e < m.len && m.s[e] != '\n') ++e;
        bool blank = true;
        for (u32 k = i; k < e; ++k)
            if (m.s[k] != ' ' && m.s[k] != '\t' && m.s[k] != '\r') { blank = false; break; }
        i = e + 1;
        if (blank) break;
    }
    if (i > m.len) i = m.len;
    // skip further blank lines
    while (i < m.len && (m.s[i] == '\n' || m.s[i] == '\r')) ++i;
    LgTok b = { m.s + i, m.len - i };
    trim_end(&b);
    return b;
}

bool push_ref(GitLog* out, u8 kind, bool head, const char* s, u32 len, u32 strip) {
    GitCommitRef r = {};
    r.kind = kind;
    r.head = head;
    r.full = git_text_add(&out->text, s, len);
    r.name = strip ? git_text_add(&out->text, s + strip, len - strip) : r.full;
    return vec_push(&out->refs, r);
}

bool parse_record(const char* rec, u32 len, bool full_message, GitLog* out) {
    LgTok f[LF_COUNT] = {};
    u32 n = 0, b = 0;
    for (u32 i = 0; i < len && n < LF_LAST; ++i) {
        if (rec[i] != 0x1e) continue;
        f[n++] = { rec + b, i - b };
        b = i + 1;
    }
    if (n < LF_LAST) return false;
    f[LF_LAST] = { rec + b, len - b };
    // tolerate the "\n" git may print between records
    while (f[LF_SHA].len && (f[LF_SHA].s[0] == '\n' || f[LF_SHA].s[0] == '\r')) { ++f[LF_SHA].s; --f[LF_SHA].len; }
    if (!lg_is_hex(f[LF_SHA].s, f[LF_SHA].len)) return false;

    GitCommit c = {};
    if (!parse_raw_date(f[LF_ADATE], &c.author_time, &c.author_tz)) return false;
    if (!parse_raw_date(f[LF_CDATE], &c.committer_time, &c.committer_tz)) return false;
    c.sha = git_text_add(&out->text, f[LF_SHA].s, f[LF_SHA].len);
    c.parent_first = out->parents.count;
    for (u32 i = 0; i < f[LF_PARENTS].len;) {
        u32 e = i;
        while (e < f[LF_PARENTS].len && f[LF_PARENTS].s[e] != ' ') ++e;
        if (e > i && lg_is_hex(f[LF_PARENTS].s + i, e - i)) {
            const u32 off = git_text_add(&out->text, f[LF_PARENTS].s + i, e - i);
            if (!vec_push(&out->parents, off)) return false;
        }
        i = e + 1;
    }
    c.parent_count = out->parents.count - c.parent_first;
    c.ref_first = out->refs.count;
    c.ref_count = git_log_parse_refs(f[LF_REFS].s, f[LF_REFS].len, out);
    c.author_name = git_text_add(&out->text, f[LF_AN].s, f[LF_AN].len);
    c.author_email = git_text_add(&out->text, f[LF_AE].s, f[LF_AE].len);
    c.committer_name = git_text_add(&out->text, f[LF_CN].s, f[LF_CN].len);
    c.committer_email = git_text_add(&out->text, f[LF_CE].s, f[LF_CE].len);
    c.subject = git_text_add(&out->text, f[LF_SUBJECT].s, f[LF_SUBJECT].len);
    LgTok last = f[LF_LAST];
    trim_end(&last);
    if (full_message) {
        c.message = git_text_add(&out->text, last.s, last.len);
        const LgTok body = body_of_message(last);
        c.body = git_text_add(&out->text, body.s, body.len);
    } else {
        c.body = git_text_add(&out->text, last.s, last.len);
    }
    return vec_push(&out->commits, c);
}

bool is_unborn_error(const ProcResult* r) {
    const char* e = r->err.data ? r->err.data : "";
    return strstr(e, "does not have any commits yet") || strstr(e, "ambiguous argument 'HEAD'") ||
           strstr(e, "bad revision 'HEAD'");
}

} // namespace

u32 git_log_parse_refs(const char* d, u32 len, GitLog* out) {
    u32 added = 0;
    u32 i = 0;
    while (i < len) {
        u32 e = i;
        while (e < len && !(d[e] == ',' && e + 1 < len && d[e + 1] == ' ')) ++e;
        const char* s = d + i;
        u32 l = e - i;
        i = e + 2;
        while (l && s[0] == ' ') { ++s; --l; }
        if (!l) continue;
        bool head = false;
        if (lg_prefix(s, l, "HEAD -> ")) {
            if (push_ref(out, GIT_REF_HEAD, false, "HEAD", 4, 0)) ++added;
            s += 8;
            l -= 8;
            head = true;
        }
        if (lg_prefix(s, l, "tag: ")) {
            s += 5;
            l -= 5;
        }
        u8 kind = GIT_REF_OTHER;
        u32 strip = 0;
        if (l == 4 && !memcmp(s, "HEAD", 4)) kind = GIT_REF_HEAD;
        else if (lg_prefix(s, l, "refs/heads/")) { kind = GIT_REF_LOCAL; strip = 11; }
        else if (lg_prefix(s, l, "refs/remotes/")) { kind = GIT_REF_REMOTE; strip = 13; }
        else if (lg_prefix(s, l, "refs/tags/")) { kind = GIT_REF_TAG; strip = 10; }
        if (strip >= l) continue;
        if (push_ref(out, kind, head, s, l, strip)) ++added;
    }
    return added;
}

bool git_log_parse(const char* data, u32 len, bool full_message, GitLog* out, Err* err) {
    git_text_add(&out->text, "", 0);
    u32 bad = 0;
    u32 i = 0;
    while (i < len) {
        const u32 b = i;
        while (i < len && data[i]) ++i;
        const u32 rlen = i - b;
        ++i;
        if (!rlen || (rlen == 1 && data[b] == '\n')) continue;
        if (!parse_record(data + b, rlen, full_message, out)) ++bad;
    }
    if (bad) {
        err_set(err, "git log: %u malformed record%s", bad, bad == 1 ? "" : "s");
        return false;
    }
    return true;
}

bool git_log(const char* repo, const GitLogOpts* o, GitLog* out, Err* err) {
    *out = {};
    const GitLogOpts def;
    if (!o) o = &def;
    if (o->rev && o->rev[0] == '-') {
        err_set(err, "invalid revision '%s'", o->rev);
        return false;
    }
    char skip[32], count[32];
    const char* args[32];
    u32 n = 0;
    args[n++] = "-c";
    args[n++] = "log.showSignature=false";
    args[n++] = "log";
    args[n++] = "-z";
    args[n++] = "--decorate=full";
    args[n++] = "--date=raw";
    args[n++] = o->full_message ? LOG_FORMAT_FULL : LOG_FORMAT_LIST;
    if (o->skip) {
        snprintf(skip, sizeof(skip), "--skip=%u", o->skip);
        args[n++] = skip;
    }
    if (o->max_count) {
        snprintf(count, sizeof(count), "--max-count=%u", o->max_count);
        args[n++] = count;
    }
    if (o->first_parent) args[n++] = "--first-parent";
    if (o->ignore_case) args[n++] = "--regexp-ignore-case";
    if (o->fixed_strings) args[n++] = "--fixed-strings";
    if (o->grep && o->grep[0]) {
        args[n++] = "--grep";
        args[n++] = o->grep;
    }
    if (o->author && o->author[0]) {
        args[n++] = "--author";
        args[n++] = o->author;
    }
    const bool from_stdin = o->stdin_revs != nullptr;
    if (from_stdin && !o->stdin_len) {
        err_set(err, "no revisions");
        return false;
    }
    if (from_stdin) args[n++] = "--stdin";
    else if (o->all) args[n++] = "--all";
    args[n++] = "--end-of-options";
    if (!o->all && !from_stdin) args[n++] = o->rev && o->rev[0] ? o->rev : "HEAD";
    args[n++] = "--";
    if (o->path && o->path[0]) args[n++] = o->path;

    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    g.cancel = o->cancel;
    if (from_stdin) {
        g.stdin_data = (const u8*)o->stdin_revs;
        g.stdin_size = o->stdin_len;
    }
    g.max_stdout = o->max_bytes ? o->max_bytes : GIT_LOG_MAX_BYTES;
    ProcResult r;
    const bool ran = git_run(&g, &r);
    if (r.out_limited) {
        // Records end in NUL: keep the complete ones within the cap (the reader may have read a little past it).
        u32 keep = r.out.count < g.max_stdout ? r.out.count : (u32)g.max_stdout;
        while (keep && r.out.data[keep - 1] != 0) --keep;
        const bool parsed = keep && git_log_parse(r.out.data, keep, o->full_message, out, err) && out->commits.count;
        proc_result_free(&r);
        if (!parsed) {
            err_set(err, "git log: a commit is larger than %llu bytes", (unsigned long long)g.max_stdout);
            return false;
        }
        out->truncated = true;
        return true;
    }
    if (!ran) {
        const bool unborn = !o->rev && !from_stdin && !r.cancelled && is_unborn_error(&r);
        if (!unborn) git_err(err, &r);
        proc_result_free(&r);
        if (unborn) git_text_add(&out->text, "", 0);
        return unborn;
    }
    const bool ok = git_log_parse(r.out.data, r.out.count, o->full_message, out, err);
    proc_result_free(&r);
    return ok;
}

// ---- search ----

namespace {

bool append_run(Vec<char>* all, const char* repo, const char* const* args, u32 n, bool* ran_ok, Err* err) {
    ProcResult r;
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    g.max_stdout = GIT_LOG_MAX_BYTES;
    *ran_ok = git_run(&g, &r);
    if (r.out_limited) {        // keep the complete records within the cap
        if (r.out.count > GIT_LOG_MAX_BYTES) r.out.count = (u32)GIT_LOG_MAX_BYTES;
        while (r.out.count && r.out.data[r.out.count - 1] != 0) --r.out.count;
        *ran_ok = true;
    }
    if (!*ran_ok && !is_unborn_error(&r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    if (*ran_ok && r.out.count) {
        if (!vec_reserve(all, all->count + r.out.count + 2)) {
            proc_result_free(&r);
            err_set(err, "out of memory");
            return false;
        }
        memcpy(all->data + all->count, r.out.data, r.out.count);
        all->count += r.out.count;
        all->data[all->count++] = 0;
    }
    proc_result_free(&r);
    return true;
}

} // namespace

bool git_log_search(const char* repo, const char* rev, const char* query, u32 max_count, GitLog* out, Err* err) {
    *out = {};
    if (rev && rev[0] == '-') {
        err_set(err, "invalid revision '%s'", rev);
        return false;
    }
    if (!max_count) max_count = 1000;
    const char* r = rev && rev[0] ? rev : "HEAD";
    char count[32];
    snprintf(count, sizeof(count), "--max-count=%u", max_count);
    Vec<char> all = {};
    bool ran;
    const u32 qlen = query ? (u32)strlen(query) : 0;
    if (!qlen) {
        const char* args[] = { "-c", "log.showSignature=false", "log", "-z", "--decorate=full", "--date=raw",
                               LOG_FORMAT_LIST, count, "--end-of-options", r, "--" };
        if (!append_run(&all, repo, args, ARRAY_COUNT(args), &ran, err)) { vec_free(&all); return false; }
    } else {
        const char* by_msg[] = { "-c", "log.showSignature=false", "log", "-z", "--decorate=full", "--date=raw",
                                 LOG_FORMAT_LIST, count, "--regexp-ignore-case", "--fixed-strings", "--grep", query,
                                 "--end-of-options", r, "--" };
        const char* by_author[] = { "-c", "log.showSignature=false", "log", "-z", "--decorate=full", "--date=raw",
                                    LOG_FORMAT_LIST, count, "--regexp-ignore-case", "--fixed-strings", "--author",
                                    query, "--end-of-options", r, "--" };
        if (!append_run(&all, repo, by_msg, ARRAY_COUNT(by_msg), &ran, err) ||
            !append_run(&all, repo, by_author, ARRAY_COUNT(by_author), &ran, err)) {
            vec_free(&all);
            return false;
        }
        if (qlen >= 4 && qlen <= 64 && lg_is_hex(query, qlen)) {
            char spec[80];
            snprintf(spec, sizeof(spec), "%s^{commit}", query);
            const char* verify[] = { "rev-parse", "-q", "--verify", spec };
            ProcResult pr;
            if (git_simple(repo, verify, ARRAY_COUNT(verify), &pr) && pr.out.count >= 40) {
                char sha[72] = {};
                u32 l = 0;
                while (l < pr.out.count && l < 64 && pr.out.data[l] != '\n' && pr.out.data[l] != '\r') { sha[l] = pr.out.data[l]; ++l; }
                const char* one[] = { "-c", "log.showSignature=false", "log", "-z", "--decorate=full", "--date=raw",
                                      LOG_FORMAT_LIST, "--max-count=1", "--end-of-options", sha, "--" };
                if (!append_run(&all, repo, one, ARRAY_COUNT(one), &ran, err)) {
                    proc_result_free(&pr);
                    vec_free(&all);
                    return false;
                }
            }
            proc_result_free(&pr);
        }
    }
    const bool parsed = git_log_parse(all.data, all.count, false, out, err);
    vec_free(&all);
    if (!parsed) return false;

    // Unique by sha (first occurrence wins), then newest first by committer time (stable).
    HashMap seen = {};
    u32 kept = 0;
    for (u32 i = 0; i < out->commits.count; ++i) {
        const char* sha = git_log_str(out, out->commits.data[i].sha);
        const u64 h = key64_str(sha);
        u32 prev;
        if (hm_get(&seen, h, &prev) && !strcmp(git_log_str(out, out->commits.data[prev].sha), sha)) continue;
        out->commits.data[kept] = out->commits.data[i];
        hm_put(&seen, h, kept);
        ++kept;
    }
    hm_free(&seen);
    out->commits.count = kept;
    if (kept > 1) {
        GitCommit* tmp = (GitCommit*)malloc(sizeof(GitCommit) * kept);
        if (tmp) {
            radix_sort(out->commits.data, tmp, kept,
                       [](const GitCommit& c) { return ~((u64)c.committer_time ^ 0x8000000000000000ull); });
            free(tmp);
        }
    }
    if (out->commits.count > max_count) out->commits.count = max_count;
    return true;
}

// ---- unpushed ----

namespace {

bool rev_list(const char* repo, const char* const* args, u32 n, GitStrList* out, bool* unborn, Err* err) {
    *unborn = false;
    ProcResult r;
    if (!git_simple(repo, args, n, &r)) {
        *unborn = is_unborn_error(&r);
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    git_text_add(&out->text, "", 0);
    for (u32 i = 0; i < r.out.count;) {
        u32 e = i;
        while (e < r.out.count && r.out.data[e] != '\n') ++e;
        u32 l = e - i;
        if (l && r.out.data[i + l - 1] == '\r') --l;
        if (lg_is_hex(r.out.data + i, l)) {
            const u32 off = git_text_add(&out->text, r.out.data + i, l);
            if (!off || !vec_push(&out->items, off)) {
                proc_result_free(&r);
                err_set(err, "out of memory");
                return false;
            }
        }
        i = e + 1;
    }
    proc_result_free(&r);
    return true;
}

} // namespace

bool git_unpushed(const char* repo, u32 max_count, GitStrList* out, bool* has_upstream, Err* err) {
    *out = {};
    if (has_upstream) *has_upstream = false;
    char count[32];
    snprintf(count, sizeof(count), "--max-count=%u", max_count ? max_count : 0xFFFFFFFFu >> 1);
    const char* up[] = { "rev-list", count, "@{upstream}..HEAD", "--" };
    bool unborn = false;
    Err ignored;
    if (rev_list(repo, up, ARRAY_COUNT(up), out, &unborn, &ignored)) {
        if (has_upstream) *has_upstream = true;
        return true;
    }
    git_str_list_free(out);
    const char* local[] = { "rev-list", count, "HEAD", "--not", "--remotes", "--" };
    if (rev_list(repo, local, ARRAY_COUNT(local), out, &unborn, err)) return true;
    git_str_list_free(out);
    if (unborn) {
        err_clear(err);
        git_text_add(&out->text, "", 0);
        return true;
    }
    return false;
}


// ---- commit detail ----

namespace {

struct DtNum {
    u32 added, removed;
    bool binary;
    const char* path;
    u32 path_len;
};

bool dt_parse_count(const char* s, u32 len, u32* v, bool* binary) {
    if (len == 1 && s[0] == '-') {
        *binary = true;
        *v = 0;
        return true;
    }
    if (!len || len > 9) return false;
    u32 x = 0;
    for (u32 i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        x = x * 10 + (u32)(s[i] - '0');
    }
    *v = x;
    return true;
}

bool dt_parse_octal(const char* s, u32 len, u32* v) {
    if (!len || len > 7) return false;
    u32 x = 0;
    for (u32 i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '7') return false;
        x = x * 8 + (u32)(s[i] - '0');
    }
    *v = x;
    return true;
}

} // namespace

bool git_diff_tree_parse(const char* data, u32 len, Vec<GitCommitFile>* files, Vec<char>* text, Err* err) {
    git_text_add(text, "", 0);
    Vec<DtNum> nums = {};
    u32 bad = 0;
    u32 i = 0;
    auto next_tok = [&](const char** s, u32* l) -> bool {
        if (i >= len) return false;
        const u32 b = i;
        while (i < len && data[i]) ++i;
        *s = data + b;
        *l = i - b;
        ++i;
        return true;
    };
    const char* t;
    u32 tl;
    while (next_tok(&t, &tl)) {
        if (!tl) continue;
        if (t[0] == ':') {
            // ":100644 100644 <sha> <sha> R100"
            const char* f[5];
            u32 fl[5], nf = 0, b = 1;
            for (u32 k = 1; k <= tl && nf < 5; ++k) {
                if (k == tl || t[k] == ' ') {
                    f[nf] = t + b;
                    fl[nf++] = k - b;
                    b = k + 1;
                }
            }
            GitCommitFile cf = {};
            if (nf != 5 || !fl[4] || !dt_parse_octal(f[0], fl[0], &cf.old_mode) || !dt_parse_octal(f[1], fl[1], &cf.new_mode)) {
                ++bad;
                continue;
            }
            cf.status = f[4][0];
            u32 score = 0;
            for (u32 k = 1; k < fl[4] && k < 4; ++k)
                if (f[4][k] >= '0' && f[4][k] <= '9') score = score * 10 + (u32)(f[4][k] - '0');
            cf.score = (u8)(score > 100 ? 100 : score);
            const char* p1;
            u32 l1;
            if (!next_tok(&p1, &l1) || !l1) { ++bad; break; }
            if (cf.status == 'R' || cf.status == 'C') {
                const char* p2;
                u32 l2;
                if (!next_tok(&p2, &l2) || !l2) { ++bad; break; }
                cf.old_path = git_text_add(text, p1, l1);
                cf.path = git_text_add(text, p2, l2);
            } else {
                cf.path = cf.old_path = git_text_add(text, p1, l1);
            }
            if (!vec_push(files, cf)) { ++bad; break; }
        } else {
            // "added\tremoved\tpath" or "added\tremoved\t" + old + new
            u32 t1 = 0;
            while (t1 < tl && t[t1] != '\t') ++t1;
            u32 t2 = t1 + 1;
            while (t2 < tl && t[t2] != '\t') ++t2;
            DtNum nr = {};
            bool b1 = false, b2 = false;
            if (t2 >= tl || !dt_parse_count(t, t1, &nr.added, &b1) || !dt_parse_count(t + t1 + 1, t2 - t1 - 1, &nr.removed, &b2)) {
                ++bad;
                continue;
            }
            nr.binary = b1 || b2;
            if (t2 + 1 < tl) {
                nr.path = t + t2 + 1;
                nr.path_len = tl - t2 - 1;
            } else {
                const char* o;
                u32 ol;
                if (!next_tok(&o, &ol) || !next_tok(&nr.path, &nr.path_len)) { ++bad; break; }
            }
            vec_push(&nums, nr);
        }
    }
    // numstat records come in the same order as the raw ones; fall back to a path search when they don't line up.
    for (u32 k = 0; k < nums.count; ++k) {
        const DtNum& nr = nums.data[k];
        GitCommitFile* target = nullptr;
        auto same = [&](const GitCommitFile& f) {
            const char* p = git_text_get(text, f.path);
            return strlen(p) == nr.path_len && !memcmp(p, nr.path, nr.path_len);
        };
        if (k < files->count && same(files->data[k])) target = &files->data[k];
        for (u32 j = 0; !target && j < files->count; ++j)
            if (same(files->data[j])) target = &files->data[j];
        if (!target) continue;
        target->added = nr.added;
        target->removed = nr.removed;
        target->binary = nr.binary;
    }
    vec_free(&nums);
    if (bad) {
        err_set(err, "git diff-tree: %u malformed record%s", bad, bad == 1 ? "" : "s");
        return false;
    }
    return true;
}

bool git_commit_detail(const char* repo, const char* rev, GitCommitDetail* out, Err* err) {
    *out = {};
    GitLogOpts o;
    o.rev = rev;
    o.max_count = 1;
    o.full_message = true;
    if (!rev || !rev[0]) {
        err_set(err, "no commit given");
        return false;
    }
    if (!git_log(repo, &o, &out->log, err)) {
        git_commit_detail_free(out);
        return false;
    }
    if (out->log.commits.count != 1) {
        err_set(err, "commit '%s' not found", rev);
        git_commit_detail_free(out);
        return false;
    }
    const GitCommit* c = &out->log.commits.data[0];
    char sha[72], parent[72];
    snprintf(sha, sizeof(sha), "%s", git_log_str(&out->log, c->sha));
    snprintf(parent, sizeof(parent), "%s", git_commit_parent(&out->log, c, 0));
    const char* args[12] = { "diff-tree", "-r", "-z", "-M", "--raw", "--numstat", "--no-commit-id" };
    u32 n = 7;
    if (c->parent_count == 0) {
        args[n++] = "--root";
        args[n++] = sha;
    } else {
        args[n++] = parent;
        args[n++] = sha;
    }
    args[n++] = "--";
    ProcResult r;
    if (!git_simple(repo, args, n, &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        git_commit_detail_free(out);
        return false;
    }
    const bool ok = git_diff_tree_parse(r.out.data, r.out.count, &out->files, &out->log.text, err);
    proc_result_free(&r);
    return ok;
}

void git_commit_detail_free(GitCommitDetail* d) {
    git_log_free(&d->log);
    vec_free(&d->files);
}
