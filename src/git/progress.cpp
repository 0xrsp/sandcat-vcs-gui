#include "git/progress.h"
#include "core/text.h"
#include "git/git.h"
#include <string.h>

namespace {

struct PhaseTitle {
    const char* title;
    u8 local, remote;       // phase without / with the "remote: " prefix
};

const PhaseTitle k_titles[] = {
    { "Enumerating objects", GPP_ENUMERATE, GPP_REMOTE_ENUMERATE },
    { "Counting objects", GPP_COUNT, GPP_REMOTE_COUNT },
    { "Compressing objects", GPP_COMPRESS, GPP_REMOTE_COMPRESS },
    { "Receiving objects", GPP_RECEIVE, GPP_RECEIVE },
    { "Resolving deltas", GPP_RESOLVE, GPP_REMOTE_RESOLVE },
    { "Writing objects", GPP_WRITE, GPP_WRITE },
    { "Updating files", GPP_CHECKOUT, GPP_CHECKOUT },
    { "Checking out files", GPP_CHECKOUT, GPP_CHECKOUT },
    { "Filtering content", GPP_LFS_FILTER, GPP_LFS_FILTER },
    { "Downloading LFS objects", GPP_LFS_DOWNLOAD, GPP_LFS_DOWNLOAD },
    { "Uploading LFS objects", GPP_LFS_UPLOAD, GPP_LFS_UPLOAD },
};

// Share of the overall fraction a phase covers for one operation; phases not listed only change the text.
struct Band {
    u8 phase;
    f32 from, to;
};

const Band k_clone[] = {
    { GPP_REMOTE_COUNT, 0.00f, 0.03f }, { GPP_REMOTE_COMPRESS, 0.03f, 0.10f }, { GPP_RECEIVE, 0.10f, 0.75f },
    { GPP_RESOLVE, 0.75f, 0.85f },      { GPP_CHECKOUT, 0.85f, 1.00f },        { GPP_LFS_FILTER, 0.85f, 1.00f },
    { GPP_LFS_DOWNLOAD, 0.85f, 1.00f },
};
const Band k_fetch[] = {
    { GPP_REMOTE_COUNT, 0.00f, 0.03f }, { GPP_REMOTE_COMPRESS, 0.03f, 0.10f }, { GPP_RECEIVE, 0.10f, 0.80f },
    { GPP_RESOLVE, 0.80f, 1.00f },
};
const Band k_pull[] = {
    { GPP_REMOTE_COUNT, 0.00f, 0.03f }, { GPP_REMOTE_COMPRESS, 0.03f, 0.10f }, { GPP_RECEIVE, 0.10f, 0.70f },
    { GPP_RESOLVE, 0.70f, 0.80f },      { GPP_CHECKOUT, 0.80f, 1.00f },        { GPP_LFS_FILTER, 0.80f, 1.00f },
    { GPP_LFS_DOWNLOAD, 0.80f, 1.00f },
};
const Band k_push[] = {
    { GPP_LFS_UPLOAD, 0.00f, 0.10f }, { GPP_COUNT, 0.10f, 0.15f },          { GPP_COMPRESS, 0.15f, 0.25f },
    { GPP_WRITE, 0.25f, 0.95f },      { GPP_REMOTE_RESOLVE, 0.95f, 1.00f },
};
const Band k_checkout[] = {
    { GPP_CHECKOUT, 0.0f, 1.0f }, { GPP_LFS_FILTER, 0.0f, 1.0f }, { GPP_LFS_DOWNLOAD, 0.0f, 1.0f },
};

bool find_band(u8 op, u8 phase, Band* out) {
    const Band* t = nullptr;
    u32 n = 0;
    switch (op) {
    case GPO_CLONE: t = k_clone; n = ARRAY_COUNT(k_clone); break;
    case GPO_FETCH: t = k_fetch; n = ARRAY_COUNT(k_fetch); break;
    case GPO_PULL: t = k_pull; n = ARRAY_COUNT(k_pull); break;
    case GPO_PUSH: t = k_push; n = ARRAY_COUNT(k_push); break;
    case GPO_CHECKOUT: t = k_checkout; n = ARRAY_COUNT(k_checkout); break;
    default: return false;
    }
    for (u32 i = 0; i < n; ++i)
        if (t[i].phase == phase) {
            *out = t[i];
            return true;
        }
    return false;
}

// Copies the printable part of a raw line: ANSI escape sequences and control bytes dropped, tabs -> space, trimmed.
u32 clean_line(const char* s, u32 len, char* out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < len; ++i) {
        const u8 c = (u8)s[i];
        if (c == 0x1B) {
            if (i + 1 < len && s[i + 1] == '[') {
                i += 2;
                while (i < len && !((u8)s[i] >= 0x40 && (u8)s[i] <= 0x7E)) ++i;     // CSI ... final byte
            } else {
                ++i;
            }
            continue;
        }
        char o = (char)c;
        if (c == '\t') o = ' ';
        else if (c < 0x20 || c == 0x7F) continue;
        if (o == ' ' && n == 0) continue;
        if (n + 1 < cap) out[n++] = o;
    }
    while (n && out[n - 1] == ' ') --n;
    out[n] = 0;
    return n;
}

bool starts(const char* s, u32 len, const char* p) {
    const u32 n = (u32)strlen(p);
    return len >= n && memcmp(s, p, n) == 0;
}

// Reads an unsigned decimal; saturates instead of overflowing. False when there is no digit.
bool read_u64(const char* s, u32 len, u32* i, u64* v) {
    u64 x = 0;
    const u32 start = *i;
    while (*i < len && s[*i] >= '0' && s[*i] <= '9') {
        const u64 d = (u64)(s[*i] - '0');
        x = x > (~0ull - d) / 10 ? ~0ull : x * 10 + d;
        ++*i;
    }
    *v = x;
    return *i > start;
}

bool contains(const ProcResult* r, const char* pat) {
    return (r->err.data && strstr(r->err.data, pat)) || (r->out.data && strstr(r->out.data, pat));
}

} // namespace

const char* git_progress_phase_name(u8 phase) {
    static const char* names[GPP_PHASE_COUNT] = {
        "none", "remote enumerate", "remote count", "remote compress", "receive", "resolve", "enumerate", "count",
        "compress", "write", "remote resolve", "checkout", "lfs filter", "lfs download", "lfs upload",
    };
    return phase < GPP_PHASE_COUNT ? names[phase] : "?";
}

bool git_progress_parse_line(const char* raw, u32 raw_len, GitProgressLine* out) {
    *out = {};
    char buf[512];
    const u32 len = clean_line(raw, raw_len, buf, sizeof(buf));
    const char* s = buf;
    u32 n = len;
    if (starts(s, n, "remote:")) {
        out->remote = true;
        s += 7;
        n -= 7;
        while (n && *s == ' ') ++s, --n;
    }
    // "<Title>: <number>"
    u32 colon = 0;
    while (colon < n && s[colon] != ':') ++colon;
    if (colon == 0 || colon >= n || colon > 64) return false;
    u32 i = colon + 1;
    while (i < n && s[i] == ' ') ++i;
    u64 v = 0;
    if (!read_u64(s, n, &i, &v)) return false;
    if (i < n && s[i] == '%') {
        out->has_percent = true;
        out->percent = v > 100 ? 100 : (u32)v;
        ++i;
        while (i < n && s[i] == ' ') ++i;
        if (i < n && s[i] == '(') {
            ++i;
            u64 cur = 0, total = 0;
            if (read_u64(s, n, &i, &cur) && i < n && s[i] == '/') {
                ++i;
                if (read_u64(s, n, &i, &total) && i < n && s[i] == ')') {
                    out->cur = cur;
                    out->total = total;
                }
            }
        }
    } else {
        out->cur = v;
    }
    out->done = n >= 5 && memcmp(s + n - 5, "done.", 5) == 0;
    for (const PhaseTitle& t : k_titles)
        if (strlen(t.title) == colon && memcmp(s, t.title, colon) == 0) {
            out->phase = out->remote ? t.remote : t.local;
            break;
        }
    return true;
}

void git_progress_init(GitProgress* p, u8 op, ProgressFn fn, void* user) {
    *p = {};
    p->op = op;
    p->fn = fn;
    p->user = user;
    p->fraction = -1.0f;
}

static void finish_line(GitProgress* p) {
    char clean[512];
    const u32 n = clean_line(p->line, p->line_len, clean, sizeof(clean));
    p->line_len = 0;
    if (!n) return;
    ++p->lines;
    GitProgressLine pl;
    if (git_progress_parse_line(clean, n, &pl) && pl.phase != GPP_NONE) {
        p->phase = pl.phase;
        p->percent = pl.has_percent ? pl.percent : 0;
        p->cur = pl.cur;
        p->total = pl.total;
        if (pl.has_percent || pl.done) {
            f32 local = pl.has_percent ? (f32)pl.percent / 100.0f : 1.0f;
            if (pl.total && pl.cur <= pl.total) local = (f32)((f64)pl.cur / (f64)pl.total);
            if (pl.done) local = 1.0f;
            Band b;
            if (p->op == GPO_GENERIC) {
                p->fraction = local;
            } else if (find_band(p->op, pl.phase, &b)) {
                const f32 f = b.from + (b.to - b.from) * local;
                if (f > p->fraction) p->fraction = f;
            }
        }
    }
    text_copy(p->text, sizeof(p->text), clean, n);
    if (p->fn) p->fn(p->user, p->fraction, p->text);
}

void git_progress_feed(GitProgress* p, const char* data, u32 len) {
    for (u32 i = 0; i < len; ++i) {
        const char c = data[i];
        if (c == '\r' || c == '\n') {
            if (p->overflow) {
                p->overflow = false;
                p->line_len = 0;
            } else {
                finish_line(p);
            }
            continue;
        }
        if (p->overflow) continue;
        if (p->line_len + 1 >= sizeof(p->line)) {
            p->overflow = true;
            p->line_len = 0;
            continue;
        }
        p->line[p->line_len++] = c;
    }
}

void git_progress_on_stderr(void* user, const char* data, u32 len) {
    if (user) git_progress_feed((GitProgress*)user, data, len);
}

// ---- failures ----

u8 git_fail_classify(const ProcResult* r) {
    if (r->cancelled) return GF_CANCELLED;
    if (r->timed_out) return GF_TIMEOUT;
    if (!r->started) return GF_ERROR;
    struct Pat {
        const char* text;
        u8 kind;
    };
    // Order matters: specific before generic ("already exists, no checkout" before "already exists", auth before
    // "unable to access").
    static const Pat pats[] = {
        { "(stale info)", GF_STALE_LEASE },
        // A branch checked out in another worktree: "fatal: 'x' is already used by worktree at '<path>'" (switch,
        // checkout, worktree add; git < 2.42: "is already checked out at '<path>'"), "error: cannot delete branch 'x'
        // used by worktree at '<path>'" (older: "Cannot delete branch 'x' checked out at '<path>'").
        { "used by worktree at '", GF_IN_WORKTREE },
        { "checked out at '", GF_IN_WORKTREE },
        { "contains modified or untracked files", GF_LOCAL_CHANGES },   // worktree remove without --force
        { "[rejected]", GF_REJECTED },
        { "reconcile divergent branches", GF_DIVERGED },
        { "Not possible to fast-forward", GF_DIVERGED },
        { "have divergent branches", GF_DIVERGED },
        { "Authentication failed", GF_AUTH },
        { "could not read Username", GF_AUTH },
        { "could not read Password", GF_AUTH },
        { "Permission denied (publickey", GF_AUTH },
        { "returned error: 401", GF_AUTH },
        { "returned error: 403", GF_AUTH },
        { "Invalid username or password", GF_AUTH },
        { "HTTP Basic: Access denied", GF_AUTH },
        { "terminal prompts disabled", GF_AUTH },
        { "Repository not found", GF_REPO_NOT_FOUND },
        { "does not appear to be a git repository", GF_REPO_NOT_FOUND },
        { "Could not resolve host", GF_NETWORK },
        { "Could not resolve hostname", GF_NETWORK },
        { "Failed to connect to", GF_NETWORK },
        { "Connection timed out", GF_NETWORK },
        { "Connection refused", GF_NETWORK },
        { "Connection reset", GF_NETWORK },
        { "unable to access", GF_NETWORK },
        { "would be overwritten by", GF_LOCAL_CHANGES },
        { "You have unstaged changes", GF_LOCAL_CHANGES },
        { "Your index contains uncommitted changes", GF_LOCAL_CHANGES },
        { "commit your changes or stash them", GF_LOCAL_CHANGES },
        { "could not restore untracked files", GF_LOCAL_CHANGES },
        { "already exists, no checkout", GF_LOCAL_CHANGES },
        { "unmerged files", GF_UNMERGED },
        { "resolve your current index first", GF_UNMERGED },
        { "You have not concluded your", GF_UNMERGED },
        { "is already in progress", GF_UNMERGED },
        { "already a rebase-merge directory", GF_UNMERGED },
        { "already a rebase-apply directory", GF_UNMERGED },
        { "needs merge", GF_UNMERGED },
        { "edit all merge conflicts", GF_UNMERGED },
        { "not fully merged", GF_NOT_FULLY_MERGED },
        { "already exists", GF_EXISTS },
        { "no tracking information", GF_NO_UPSTREAM },
        { "has no upstream branch", GF_NO_UPSTREAM },
        { "is now empty", GF_EMPTY },
        { "nothing to commit", GF_EMPTY },
    };
    for (const Pat& p : pats)
        if (contains(r, p.text)) return p.kind;
    // "fatal: repository 'https://host/o/r/' not found"
    if (contains(r, "fatal: repository '") && contains(r, "' not found")) return GF_REPO_NOT_FOUND;
    return GF_ERROR;
}

const char* git_fail_name(u8 kind) {
    static const char* names[GF_KIND_COUNT] = {
        "none", "error", "cancelled", "timeout", "auth", "repo-not-found", "network", "diverged", "rejected",
        "stale-lease", "local-changes", "unmerged", "not-fully-merged", "dirty", "exists", "no-upstream", "empty",
        "in-worktree",
    };
    return kind < GF_KIND_COUNT ? names[kind] : "?";
}

const char* git_outcome_name(u8 outcome) {
    static const char* names[] = { "done", "up-to-date", "fast-forward", "merged", "rebased", "conflicts", "nothing",
                                   "stashed" };
    return outcome < ARRAY_COUNT(names) ? names[outcome] : "?";
}

bool git_op_fail(const ProcResult* r, GitOpResult* out, Err* err) {
    if (out) {
        out->fail = git_fail_classify(r);
        out->outcome = GO_DONE;
    }
    if (!err) return false;
    git_error_text(r, err->msg, sizeof(err->msg));
    if (r->cancelled) {
        strncpy_s(err->msg, "cancelled", _TRUNCATE);
        return false;
    }
    // Push rejections: "error: failed to push some refs" alone says nothing; add the per-ref lines. They come as
    // "!\t<src>:<dst>\t[rejected] (reason)" on stdout with --porcelain, or " ! [rejected] ..." on stderr.
    u32 n = (u32)strlen(err->msg);
    auto add_lines = [&](const char* text, const char* prefix) {
        for (const char* line = text; line && *line;) {
            const char* end = line;
            while (*end && *end != '\n') ++end;
            if (starts(line, (u32)(end - line), prefix) && n + 2 < sizeof(err->msg)) {
                err->msg[n++] = '\n';
                for (const char* c = line; c < end && n + 1 < sizeof(err->msg); ++c)
                    if ((u8)*c >= 0x20 || *c == '\t') err->msg[n++] = *c == '\t' ? ' ' : *c;
                err->msg[n] = 0;
            }
            line = *end ? end + 1 : end;
        }
    };
    add_lines(r->out.data, "!\t");
    add_lines(r->err.data, " ! ");
    return false;
}

void git_op_ok(GitOpResult* out, u8 outcome) {
    if (out) *out = { GF_NONE, outcome };
}

bool git_op_bad_arg(const char* what, const char* s, GitOpResult* out, Err* err) {
    err_set(err, "invalid %s: '%s'", what, s ? s : "");
    if (out) *out = { GF_ERROR, GO_DONE };
    return false;
}

bool git_arg_ok(const char* s) {
    if (!s || !s[0] || s[0] == '-') return false;
    for (; *s; ++s)
        if ((u8)*s < 0x20 || *s == 0x7F) return false;
    return true;
}

bool git_url_ok(const char* url) {
    if (!git_arg_ok(url)) return false;
    while (*url == ' ' || *url == '\t') ++url;
    // "<transport>::<address>" selects git-remote-<transport>: ext runs the address as a command, fd talks to file
    // descriptors. Other helpers (https::, persistent-https::, ...) are what their names say.
    return _strnicmp(url, "ext::", 5) != 0 && _strnicmp(url, "fd::", 4) != 0;
}
