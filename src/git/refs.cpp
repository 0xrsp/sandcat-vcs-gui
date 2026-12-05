#include "git/refs.h"
#include "core/hashkey.h"
#include "zc/hashmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The upstream's short name field stays empty: `%(upstream:short)` looks up every candidate ref of every branch
// (~0.3 ms per branch on Windows); the parser strips refs/remotes/ / refs/heads/ itself.
static const char BRANCH_FORMAT[] =
    "--format=%(refname)%1e%(objectname)%1e%(upstream)%1e%1e%(upstream:remotename)%1e"
    "%(upstream:track,nobracket)%1e%(HEAD)%1e%(symref)%1e%(worktreepath)%1e%(committerdate:raw)%1e"
    "%(contents:subject)%00";
// Same fields, the track one empty too: no ahead / behind walk per branch.
static const char BRANCH_FORMAT_NO_TRACK[] =
    "--format=%(refname)%1e%(objectname)%1e%(upstream)%1e%1e%(upstream:remotename)%1e"
    "%1e%(HEAD)%1e%(symref)%1e%(worktreepath)%1e%(committerdate:raw)%1e"
    "%(contents:subject)%00";
enum { BF_REF, BF_SHA, BF_UP, BF_UP_SHORT, BF_UP_REMOTE, BF_TRACK, BF_HEAD, BF_SYMREF, BF_WORKTREE, BF_DATE, BF_SUBJECT, BF_COUNT };

static const char TAG_FORMAT[] =
    "--format=%(refname)%1e%(objecttype)%1e%(objectname)%1e%(*objectname)%1e%(creatordate:raw)%1e"
    "%(contents:subject)%00";
enum { TF_REF, TF_TYPE, TF_SHA, TF_PEELED, TF_DATE, TF_SUBJECT, TF_COUNT };

namespace {

struct RfTok {
    const char* s;
    u32 len;
};

bool rf_prefix(RfTok t, const char* p) {
    const u32 pl = (u32)strlen(p);
    return t.len >= pl && !memcmp(t.s, p, pl);
}

bool rf_is(RfTok t, const char* s) { return t.len == strlen(s) && !memcmp(t.s, s, t.len); }

// Iterates for-each-ref records ("...\0\n"): fields split on 0x1E. Returns false at the end.
bool next_record(const char* data, u32 len, u32* pos, RfTok* f, u32 nf, u32* got) {
    while (*pos < len && (data[*pos] == '\n' || data[*pos] == '\r')) ++*pos;
    if (*pos >= len) return false;
    const u32 b = *pos;
    u32 e = b;
    while (e < len && data[e]) ++e;
    *pos = e + 1;
    u32 n = 0, fb = b;
    for (u32 i = b; i <= e && n < nf; ++i) {
        if (i == e || data[i] == 0x1e) {
            f[n++] = { data + fb, i - fb };
            fb = i + 1;
        }
    }
    *got = n;
    return true;
}

bool parse_u32(const char* s, u32 len, u32* v) {
    if (!len || len > 9) return false;
    u32 x = 0;
    for (u32 i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        x = x * 10 + (u32)(s[i] - '0');
    }
    *v = x;
    return true;
}

void parse_date(RfTok t, i64* time, i32* tz) {
    *time = 0;
    *tz = 0;
    u32 i = 0;
    while (i < t.len && i < 18 && t.s[i] >= '0' && t.s[i] <= '9') *time = *time * 10 + (t.s[i++] - '0');
    if (i + 6 == t.len && t.s[i] == ' ' && (t.s[i + 1] == '+' || t.s[i + 1] == '-')) {
        u32 hhmm = 0;
        if (parse_u32(t.s + i + 2, 4, &hhmm)) {
            const i32 m = (i32)(hhmm / 100 * 60 + hhmm % 100);
            *tz = t.s[i + 1] == '-' ? -m : m;
        }
    }
}

// "ahead 3, behind 2" / "ahead 3" / "behind 2" / "gone" / ""
void parse_track(RfTok t, GitBranch* b) {
    if (rf_is(t, "gone")) {
        b->upstream_gone = true;
        return;
    }
    u32 i = 0;
    while (i < t.len) {
        u32 e = i;
        while (e < t.len && t.s[e] != ',') ++e;
        RfTok part = { t.s + i, e - i };
        while (part.len && part.s[0] == ' ') { ++part.s; --part.len; }
        if (rf_prefix(part, "ahead ")) parse_u32(part.s + 6, part.len - 6, &b->ahead);
        else if (rf_prefix(part, "behind ")) parse_u32(part.s + 7, part.len - 7, &b->behind);
        i = e + 1;
    }
}

} // namespace

bool git_branches_parse(const char* data, u32 len, GitRefs* out, Err* err) {
    git_text_add(&out->text, "", 0);
    out->head = ~0u;
    u32 pos = 0, bad = 0;
    RfTok f[BF_COUNT];
    u32 n;
    while (next_record(data, len, &pos, f, BF_COUNT, &n)) {
        if (n != BF_COUNT) { ++bad; continue; }
        const bool local = rf_prefix(f[BF_REF], "refs/heads/");
        const bool remote = rf_prefix(f[BF_REF], "refs/remotes/");
        const u32 strip = local ? 11 : remote ? 13 : 0;
        if (!strip || f[BF_REF].len <= strip) { ++bad; continue; }
        RfTok name = { f[BF_REF].s + strip, f[BF_REF].len - strip };
        if (remote && f[BF_SYMREF].len) {
            // refs/remotes/origin/HEAD -> refs/remotes/origin/main
            if (name.len > 5 && !memcmp(name.s + name.len - 5, "/HEAD", 5) && rf_prefix(f[BF_SYMREF], "refs/remotes/")) {
                const RfTok rem = { name.s, name.len - 5 };
                const RfTok target = { f[BF_SYMREF].s + 13, f[BF_SYMREF].len - 13 };
                if (target.len > rem.len + 1 && !memcmp(target.s, rem.s, rem.len) && target.s[rem.len] == '/') {
                    GitRemoteHead h = {};
                    h.remote = git_text_add(&out->text, rem.s, rem.len);
                    h.branch = git_text_add(&out->text, target.s + rem.len + 1, target.len - rem.len - 1);
                    vec_push(&out->remote_heads, h);
                }
            }
            continue;
        }
        GitBranch b = {};
        b.refname = git_text_add(&out->text, f[BF_REF].s, f[BF_REF].len);
        b.name = git_text_add(&out->text, name.s, name.len);
        b.sha = git_text_add(&out->text, f[BF_SHA].s, f[BF_SHA].len);
        b.remote_branch = remote;
        if (remote) {
            u32 slash = 0;
            while (slash < name.len && name.s[slash] != '/') ++slash;
            if (slash < name.len) b.remote = git_text_add(&out->text, name.s, slash);
        } else {
            b.upstream = git_text_add(&out->text, f[BF_UP].s, f[BF_UP].len);
            RfTok up_short = f[BF_UP_SHORT];
            if (!up_short.len && f[BF_UP].len) {    // "refs/remotes/origin/main" -> "origin/main"
                const u32 strip_up = rf_prefix(f[BF_UP], "refs/remotes/") ? 13 : rf_prefix(f[BF_UP], "refs/heads/") ? 11 : 0;
                up_short = { f[BF_UP].s + strip_up, f[BF_UP].len - strip_up };
            }
            b.upstream_name = git_text_add(&out->text, up_short.s, up_short.len);
            b.remote = git_text_add(&out->text, f[BF_UP_REMOTE].s, f[BF_UP_REMOTE].len);
            parse_track(f[BF_TRACK], &b);
            b.is_head = rf_is(f[BF_HEAD], "*");
        }
        b.worktree = git_text_add(&out->text, f[BF_WORKTREE].s, f[BF_WORKTREE].len);
        b.subject = git_text_add(&out->text, f[BF_SUBJECT].s, f[BF_SUBJECT].len);
        parse_date(f[BF_DATE], &b.committer_time, &b.committer_tz);
        if (b.is_head) out->head = out->branches.count;
        if (!vec_push(&out->branches, b)) {
            err_set(err, "out of memory");
            return false;
        }
    }
    if (bad) {
        err_set(err, "git for-each-ref: %u malformed record%s", bad, bad == 1 ? "" : "s");
        return false;
    }
    return true;
}

bool git_branches(const char* repo, GitRefs* out, Err* err) { return git_branches_ex(repo, GIT_TRACK_ALL, out, err); }

void git_refs_mark_gone(GitRefs* r) {
    HashMap names = {};
    for (u32 i = 0; i < r->branches.count; ++i) hm_put(&names, key64_str(git_refs_str(r, r->branches.data[i].refname)), i);
    for (u32 i = 0; i < r->branches.count; ++i) {
        GitBranch& b = r->branches.data[i];
        const char* up = git_refs_str(r, b.upstream);
        if (b.remote_branch || !up[0]) continue;
        // Only refs we listed can be checked; an upstream elsewhere (refs/other/...) is taken as present.
        if (strncmp(up, "refs/heads/", 11) != 0 && strncmp(up, "refs/remotes/", 13) != 0) continue;
        u32 k;
        b.upstream_gone = !(hm_get(&names, key64_str(up), &k) && !strcmp(git_refs_str(r, r->branches.data[k].refname), up));
    }
    hm_free(&names);
}

bool git_branches_ex(const char* repo, u8 track, GitRefs* out, Err* err) {
    *out = {};
    const bool all = track == GIT_TRACK_ALL;
    const char* args[] = { "for-each-ref", all ? BRANCH_FORMAT : BRANCH_FORMAT_NO_TRACK, "refs/heads", "refs/remotes" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        out->head = ~0u;
        return false;
    }
    const bool ok = git_branches_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    if (!all) git_refs_mark_gone(out);
    return ok;
}

void git_refs_free(GitRefs* r) {
    vec_free(&r->branches);
    vec_free(&r->remote_heads);
    vec_free(&r->text);
    *r = {};
    r->head = ~0u;
}

u32 git_refs_find(const GitRefs* r, const char* name, bool remote) {
    for (u32 i = 0; i < r->branches.count; ++i) {
        const GitBranch& b = r->branches.data[i];
        if (b.remote_branch == remote && !strcmp(git_refs_str(r, b.name), name)) return i;
    }
    return ~0u;
}

const char* git_refs_default_branch(const GitRefs* r, const char* remote) {
    const char* want = remote && remote[0] ? remote : "origin";
    for (u32 i = 0; i < r->remote_heads.count; ++i)
        if (!strcmp(git_refs_str(r, r->remote_heads.data[i].remote), want)) return git_refs_str(r, r->remote_heads.data[i].branch);
    if (!(remote && remote[0]) && r->remote_heads.count) return git_refs_str(r, r->remote_heads.data[0].branch);
    static const char* const candidates[] = { "main", "master" };
    for (const char* c : candidates)
        if (git_refs_find(r, c, false) != ~0u) return c;
    char buf[300];
    for (const char* c : candidates) {
        snprintf(buf, sizeof(buf), "%s/%s", want, c);
        if (git_refs_find(r, buf, true) != ~0u) return c;
    }
    return "";
}

bool git_default_branch(const char* repo, const char* remote, char* out, u32 cap, Err* err) {
    if (cap) out[0] = 0;
    GitRefs refs;
    if (!git_branches(repo, &refs, err)) {
        git_refs_free(&refs);
        return false;
    }
    snprintf(out, cap, "%s", git_refs_default_branch(&refs, remote));
    git_refs_free(&refs);
    return true;
}

// ---- tags ----

bool git_tags_parse(const char* data, u32 len, GitTags* out, Err* err) {
    git_text_add(&out->text, "", 0);
    u32 pos = 0, bad = 0;
    RfTok f[TF_COUNT];
    u32 n;
    while (next_record(data, len, &pos, f, TF_COUNT, &n)) {
        if (n != TF_COUNT || !rf_prefix(f[TF_REF], "refs/tags/") || f[TF_REF].len <= 10) { ++bad; continue; }
        GitTag t = {};
        t.refname = git_text_add(&out->text, f[TF_REF].s, f[TF_REF].len);
        t.name = git_text_add(&out->text, f[TF_REF].s + 10, f[TF_REF].len - 10);
        t.annotated = rf_is(f[TF_TYPE], "tag");
        if (t.annotated) {
            t.tag_object = git_text_add(&out->text, f[TF_SHA].s, f[TF_SHA].len);
            t.sha = git_text_add(&out->text, f[TF_PEELED].s, f[TF_PEELED].len);
        } else {
            t.sha = git_text_add(&out->text, f[TF_SHA].s, f[TF_SHA].len);
        }
        i32 tz;
        parse_date(f[TF_DATE], &t.time, &tz);
        t.subject = git_text_add(&out->text, f[TF_SUBJECT].s, f[TF_SUBJECT].len);
        if (!vec_push(&out->tags, t)) {
            err_set(err, "out of memory");
            return false;
        }
    }
    if (bad) {
        err_set(err, "git for-each-ref: %u malformed tag record%s", bad, bad == 1 ? "" : "s");
        return false;
    }
    return true;
}

bool git_tags(const char* repo, GitTags* out, Err* err) {
    *out = {};
    const char* args[] = { "for-each-ref", "--sort=-creatordate", TAG_FORMAT, "refs/tags" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = git_tags_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}

void git_tags_free(GitTags* t) {
    vec_free(&t->tags);
    vec_free(&t->text);
}

// ---- ahead / behind ----

static bool full_sha(const char* s) {
    u32 n = 0;
    for (; s[n]; ++n)
        if (!((s[n] >= '0' && s[n] <= '9') || (s[n] >= 'a' && s[n] <= 'f'))) return false;
    return n == 40 || n == 64;
}

const char* git_branch_ref(const char* repo, const char* name, char* out, u32 cap) {
    if (!cap) return out;
    out[0] = 0;
    if (!name || strlen(name) >= cap) return out;
    strcpy_s(out, cap, name);
    if (!name[0] || name[0] == '-' || !strncmp(name, "refs/", 5) || full_sha(name)) return out;
    // git's lookup order: refs/<n>, refs/tags/<n>, refs/heads/<n>, refs/remotes/<n>. Only when one of the first two
    // exists does the branch need its full name (which also shows in git's merge message, so not always).
    char cand[4][600];
    static const char* const pre[4] = { "refs/", "refs/tags/", "refs/heads/", "refs/remotes/" };
    u32 len[4];
    for (u32 i = 0; i < 4; ++i) {
        const int n = snprintf(cand[i], sizeof(cand[i]), "%s%s", pre[i], name);
        if (n <= 0 || (u32)n >= sizeof(cand[i])) return out;
        len[i] = (u32)n;
    }
    // Patterns match whole refs or prefixes up to a '/': only an exact line counts.
    const char* args[] = { "for-each-ref", "--format=%(refname)", "--end-of-options", cand[0], cand[1], cand[2], cand[3] };
    ProcResult r;
    if (git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        bool found[4] = {};
        const char* p = r.out.data;
        const char* end = p + r.out.count;
        while (p && p < end) {
            const char* nl = (const char*)memchr(p, '\n', (size_t)(end - p));
            const size_t l = (size_t)((nl ? nl : end) - p);
            for (u32 i = 0; i < 4; ++i)
                if (l == len[i] && !memcmp(p, cand[i], l)) found[i] = true;
            p = nl ? nl + 1 : end;
        }
        const char* full = found[2] ? cand[2] : found[3] ? cand[3] : nullptr;
        if (full && (found[0] || found[1]) && strlen(full) < cap) strcpy_s(out, cap, full);
    }
    proc_result_free(&r);
    return out;
}

bool git_ahead_behind(const char* repo, const char* a, const char* b, u32* ahead, u32* behind, Err* err) {
    *ahead = *behind = 0;
    if (!a || !b || !a[0] || !b[0] || a[0] == '-' || b[0] == '-') {
        err_set(err, "invalid revisions");
        return false;
    }
    char fa[600], fb[600];
    a = git_branch_ref(repo, a, fa, sizeof(fa));
    b = git_branch_ref(repo, b, fb, sizeof(fb));
    if (!a[0] || !b[0]) {
        err_set(err, "invalid revisions");
        return false;
    }
    const size_t la = strlen(a), lb = strlen(b);
    char* range = (char*)malloc(la + lb + 4);
    if (!range) {
        err_set(err, "out of memory");
        return false;
    }
    memcpy(range, a, la);
    memcpy(range + la, "...", 3);
    memcpy(range + la + 3, b, lb + 1);
    const char* args[] = { "rev-list", "--left-right", "--count", "--end-of-options", range, "--" };
    ProcResult r;
    const bool ran = git_simple(repo, args, ARRAY_COUNT(args), &r);
    free(range);
    if (!ran) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    // "L\tR\n"
    const char* s = r.out.data;
    u32 i = 0, t = 0;
    while (i < r.out.count && s[i] != '\t') ++i;
    t = i + 1;
    u32 e = t;
    while (e < r.out.count && s[e] >= '0' && s[e] <= '9') ++e;
    const bool ok = i < r.out.count && parse_u32(s, i, ahead) && parse_u32(s + t, e - t, behind);
    if (!ok) err_set(err, "git rev-list --count: unexpected output");
    proc_result_free(&r);
    return ok;
}

// ---- recent branches ----

namespace {

void add_recent(const char* s, u32 len, const GitStrList* existing, u32 limit, GitStrList* out) {
    if (!len || out->items.count >= limit || len >= 1024) return;
    char name[1024];
    memcpy(name, s, len);
    name[len] = 0;
    const char* n = strncmp(name, "refs/heads/", 11) == 0 ? name + 11 : name;
    if (!git_str_list_contains(existing, n) || git_str_list_contains(out, n)) return;
    const u32 off = git_text_add_str(&out->text, n);
    if (off) vec_push(&out->items, off);
}

} // namespace

void git_recent_from_reflog(const char* data, u32 len, const GitStrList* existing, u32 limit, GitStrList* out) {
    git_text_add(&out->text, "", 0);
    static const char prefix[] = "checkout: moving from ";
    const u32 pl = sizeof(prefix) - 1;
    u32 i = 0;
    while (i < len && out->items.count < limit) {
        const u32 b = i;
        while (i < len && data[i]) ++i;
        const char* rec = data + b;
        u32 rl = i - b;
        ++i;
        while (rl && (rec[0] == '\n' || rec[0] == '\r')) { ++rec; --rl; }
        while (rl && (rec[rl - 1] == '\n' || rec[rl - 1] == '\r')) --rl;
        if (rl <= pl || memcmp(rec, prefix, pl)) continue;
        // "X to Y": names have no spaces, so split at the last " to ".
        const char* rest = rec + pl;
        const u32 rlen = rl - pl;
        u32 sep = ~0u;
        for (u32 k = 0; k + 4 <= rlen; ++k)
            if (!memcmp(rest + k, " to ", 4)) sep = k;
        if (sep == ~0u) continue;
        add_recent(rest + sep + 4, rlen - sep - 4, existing, limit, out);
        add_recent(rest, sep, existing, limit, out);
    }
}

// `git log -g HEAD` checkout entries -> out. No reflog yet (unborn branch, or reflogs disabled): nothing recent.
static void recent_from_head_reflog(const char* repo, const GitStrList* existing, u32 limit, GitStrList* out) {
    const char* args[] = { "log", "-g", "-z", "--format=%gs", "--max-count=2000", "HEAD", "--" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        proc_result_free(&r);
        git_text_add(&out->text, "", 0);
        return;
    }
    git_recent_from_reflog(r.out.data, r.out.count, existing, limit ? limit : 5, out);
    proc_result_free(&r);
}

bool git_recent_branches(const char* repo, u32 limit, GitStrList* out, Err* err) {
    *out = {};
    GitStrList existing = {};
    {
        const char* args[] = { "for-each-ref", "--format=%(refname:lstrip=2)", "refs/heads" };
        ProcResult r;
        if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
            git_err(err, &r);
            proc_result_free(&r);
            return false;
        }
        git_text_add(&existing.text, "", 0);
        for (u32 i = 0; i < r.out.count;) {
            u32 e = i;
            while (e < r.out.count && r.out.data[e] != '\n') ++e;
            u32 l = e - i;
            if (l && r.out.data[i + l - 1] == '\r') --l;
            const u32 off = l ? git_text_add(&existing.text, r.out.data + i, l) : 0;
            if (off) vec_push(&existing.items, off);
            i = e + 1;
        }
        proc_result_free(&r);
    }
    recent_from_head_reflog(repo, &existing, limit, out);
    git_str_list_free(&existing);
    return true;
}

bool git_recent_branches_of(const char* repo, const GitRefs* refs, u32 limit, GitStrList* out, Err* err) {
    *out = {};
    GitStrList existing = {};
    git_text_add(&existing.text, "", 0);
    for (u32 i = 0; i < refs->branches.count; ++i) {
        if (refs->branches.data[i].remote_branch) continue;
        const u32 off = git_text_add_str(&existing.text, git_refs_str(refs, refs->branches.data[i].name));
        if (off && !vec_push(&existing.items, off)) {
            git_str_list_free(&existing);
            err_set(err, "out of memory");
            return false;
        }
    }
    recent_from_head_reflog(repo, &existing, limit, out);
    git_str_list_free(&existing);
    return true;
}
