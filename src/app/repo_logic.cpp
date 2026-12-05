#include "app/repo_logic.h"
#include "zc/str.h"
#include "zc/timer.h"
#include "git/log.h"
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

// ---- ignored paths ------------------------------------------------------------------------------------------------

namespace {

// ASCII lower case, '\\' -> '/', no trailing '/'. False when it doesn't fit.
bool ign_norm(const char* in, u32 len, char* out, u32 cap) {
    while (len && (in[len - 1] == '/' || in[len - 1] == '\\')) --len;
    if (!len || len >= cap) return false;
    for (u32 i = 0; i < len; ++i) {
        const char c = in[i];
        out[i] = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    }
    out[len] = 0;
    return true;
}

// Index of the normalised path p[0..len) in the set, or ~0u.
u32 ign_find(const RepoIgnoreSet* s, const char* p, u32 len) {
    u32 i;
    if (!hm_get(&s->map, hash64(p, len), &i) || i >= s->paths.count) return ~0u;
    const char* e = text_get(&s->text, s->paths.data[i]);
    return strlen(e) == len && !memcmp(e, p, len) ? i : ~0u;
}

}  // namespace

void repo_ignore_build(RepoIgnoreSet* s, const GitStrList* ignored) {
    repo_ignore_free(s);
    text_add(&s->text, "", 0);
    char buf[2048];
    for (u32 i = 0; i < ignored->items.count; ++i) {
        const char* p = git_str_list_get(ignored, i);
        const u32 len = (u32)strlen(p);
        if (!ign_norm(p, len, buf, sizeof(buf))) continue;
        const u32 nl = (u32)strlen(buf);
        if (ign_find(s, buf, nl) != ~0u) continue;
        const u32 off = text_add(&s->text, buf, nl);
        if (!off || !vec_push(&s->paths, off) || !vec_push(&s->is_dir, (u8)(p[len - 1] == '/'))) break;
        hm_put(&s->map, hash64(buf, nl), s->paths.count - 1);
    }
}

bool repo_ignore_has(const RepoIgnoreSet* s, const char* rel) {
    if (!s || !s->paths.count || !rel) return false;
    char p[2048];
    if (!ign_norm(rel, (u32)strlen(rel), p, sizeof(p))) return false;
    const u32 len = (u32)strlen(p);
    if (ign_find(s, p, len) != ~0u) return true;            // the ignored file / folder itself
    for (u32 i = 1; i < len; ++i) {                          // a folder above it
        if (p[i] != '/') continue;
        const u32 k = ign_find(s, p, i);
        if (k != ~0u && s->is_dir.data[k]) return true;
    }
    return false;
}

void repo_ignore_free(RepoIgnoreSet* s) {
    vec_free(&s->text);
    vec_free(&s->paths);
    vec_free(&s->is_dir);
    hm_free(&s->map);
}

// ---- snapshot -----------------------------------------------------------------------------------------------------

RepoSnap* repo_snap_new() {
    RepoSnap* s = (RepoSnap*)calloc(1, sizeof(RepoSnap));
    if (s) {
        s->our_stash = -1;
        s->refs.head = ~0u;
    }
    return s;
}

void repo_snap_free(RepoSnap* s) {
    if (!s) return;
    git_status_free(&s->status);
    git_repo_state_free(&s->state);
    git_refs_free(&s->refs);
    git_tags_free(&s->tags);
    git_stash_list_free(&s->stashes);
    git_remotes_free(&s->remotes);
    git_str_list_free(&s->unpushed);
    git_str_list_free(&s->recent);
    git_str_list_free(&s->ignored);
    repo_ignore_free(&s->ignore);
    git_wt_list_free(&s->worktrees);
    free(s);
}

namespace {

template <class T> bool vec_copy(Vec<T>* to, const Vec<T>& from) {
    *to = {};
    if (!from.count) return true;
    if (!vec_reserve(to, from.count)) return false;
    memcpy(to->data, from.data, sizeof(T) * from.count);
    to->count = from.count;
    return true;
}

bool copy_str_list(GitStrList* to, const GitStrList& from) { return vec_copy(&to->items, from.items) && vec_copy(&to->text, from.text); }

i64 file_time_unix(const char* path) {
    wchar_t w[1100];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path) || !GetFileAttributesExW(w, GetFileExInfoStandard, &a)) return 0;
    const u64 t = ((u64)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    return (i64)(t / 10000000ull) - 11644473600ll;
}

}  // namespace

bool repo_snap_copy(const RepoSnap* from, u32 parts, RepoSnap* to) {
    bool ok = true;
    if (parts & RP_STATUS) {
        to->status = from->status;
        ok &= vec_copy(&to->status.entries, from->status.entries) && vec_copy(&to->status.text, from->status.text);
        ok &= copy_str_list(&to->ignored, from->ignored);
        repo_ignore_build(&to->ignore, &to->ignored);
    }
    if (parts & RP_BRANCHES) {
        to->refs = from->refs;
        ok &= vec_copy(&to->refs.branches, from->refs.branches) && vec_copy(&to->refs.remote_heads, from->refs.remote_heads) &&
              vec_copy(&to->refs.text, from->refs.text);
        memcpy(to->default_branch, from->default_branch, sizeof(to->default_branch));
    }
    if (parts & RP_RECENT) ok &= copy_str_list(&to->recent, from->recent);
    if (parts & RP_TAGS) ok &= vec_copy(&to->tags.tags, from->tags.tags) && vec_copy(&to->tags.text, from->tags.text);
    if (parts & RP_STASH) ok &= vec_copy(&to->stashes.entries, from->stashes.entries) && vec_copy(&to->stashes.text, from->stashes.text);
    if (parts & RP_REMOTES) ok &= vec_copy(&to->remotes.remotes, from->remotes.remotes) && vec_copy(&to->remotes.text, from->remotes.text);
    if (parts & RP_UNPUSHED) {
        ok &= copy_str_list(&to->unpushed, from->unpushed);
        to->has_upstream = from->has_upstream;
    }
    if (parts & RP_IDENTITY) to->identity = from->identity;
    if (parts & RP_WORKTREES) ok &= vec_copy(&to->worktrees.items, from->worktrees.items) && vec_copy(&to->worktrees.text, from->worktrees.text);
    return ok;
}

namespace {

// One job = one or two dependent git calls writing only their own fields of the snapshot.
enum SnapJob : u8 {
    SJ_OPEN, SJ_STATUS, SJ_BRANCHES, SJ_TAGS, SJ_STASH, SJ_REMOTES, SJ_IDENTITY, SJ_RECENT, SJ_UNPUSHED, SJ_WORKTREES, SJ_COUNT
};

struct SnapRun {
    const RepoSnapReq* q;
    RepoSnap* s;
    u8 jobs[SJ_COUNT];
    u32 job_count;
    std::atomic<u32> next;
    bool ok[SJ_COUNT];
    Err err[SJ_COUNT];
    bool status_ok;
    Err status_err;
};

bool stopped(const SnapRun* r) { return r->q->cancel && r->q->cancel->load(std::memory_order_relaxed); }

// Moves the '!' entries out of the status table into s->ignored (views never see ignored files).
void split_ignored(RepoSnap* s) {
    GitStatus* st = &s->status;
    git_text_add(&s->ignored.text, "", 0);
    u32 kept = 0;
    for (u32 i = 0; i < st->entries.count; ++i) {
        const GitStatusEntry& e = st->entries.data[i];
        if (e.kind != GSK_IGNORED) {
            st->entries.data[kept++] = e;
            continue;
        }
        const u32 off = git_text_add_str(&s->ignored.text, git_status_str(st, e.path));
        if (off) vec_push(&s->ignored.items, off);
    }
    st->entries.count = kept;
    repo_ignore_build(&s->ignore, &s->ignored);
}

void run_job(SnapRun* r, u8 job) {
    const RepoSnapReq* q = r->q;
    RepoSnap* s = r->s;
    Err* e = &r->err[job];
    bool ok = true;
    switch (job) {
    case SJ_OPEN: ok = git_repo_open(q->repo, q->open, e); break;
    case SJ_STATUS: {
        GitStatusOpts so;
        so.cancel = q->cancel;
        so.ignored_matching = true;
        r->status_ok = git_status(q->repo, &so, &s->status, &r->status_err);
        if (!r->status_ok) return;
        split_ignored(s);
        break;
    }
    case SJ_BRANCHES:
        ok = git_branches_ex(q->repo, GIT_TRACK_GONE_ONLY, &s->refs, e);
        snprintf(s->default_branch, sizeof(s->default_branch), "%s", git_refs_default_branch(&s->refs, nullptr));
        if ((q->parts & RP_RECENT) && !stopped(r)) {
            Err e2 = {};
            const bool ok2 = git_recent_branches_of(q->repo, &s->refs, 5, &s->recent, &e2);
            if (ok && !ok2) *e = e2;
            ok = ok && ok2;
        }
        break;
    case SJ_TAGS: ok = git_tags(q->repo, &s->tags, e); break;
    case SJ_STASH: ok = git_stash_list(q->repo, &s->stashes, e); break;
    case SJ_REMOTES: ok = git_remotes(q->repo, &s->remotes, e); break;
    case SJ_IDENTITY: ok = git_identity(q->repo, &s->identity, e); break;
    case SJ_RECENT: ok = git_recent_branches_of(q->repo, &s->refs, 5, &s->recent, e); break;     // refs copied
    case SJ_UNPUSHED: ok = git_unpushed(q->repo, 1000, &s->unpushed, &s->has_upstream, e); break;
    case SJ_WORKTREES: ok = git_wt_list(q->repo, &s->worktrees, e); break;
    default: break;
    }
    r->ok[job] = ok;
}

void run_jobs(SnapRun* r) {
    for (;;) {
        const u32 i = r->next.fetch_add(1);
        if (i >= r->job_count || stopped(r)) return;
        run_job(r, r->jobs[i]);
    }
}

DWORD WINAPI snap_thread(void* p) {
    run_jobs((SnapRun*)p);
    return 0;
}

}  // namespace

bool repo_snap_build(const RepoSnapReq* q, RepoSnap* s, Err* err) {
    SnapRun* r = (SnapRun*)calloc(1, sizeof(SnapRun));
    if (!r) {
        err_set(err, "out of memory");
        return false;
    }
    r->q = q;
    r->s = s;
    r->status_ok = true;
    const u32 p = q->parts & RP_ALL;
    s->parts = p;
    // Longest first: status walks the working tree, branches may walk history; opening is 3 calls in a row.
    if (q->open) r->jobs[r->job_count++] = SJ_OPEN;
    if (p & RP_STATUS) r->jobs[r->job_count++] = SJ_STATUS;
    if (p & RP_BRANCHES) r->jobs[r->job_count++] = SJ_BRANCHES;
    if (p & RP_UNPUSHED) r->jobs[r->job_count++] = SJ_UNPUSHED;
    if (p & RP_TAGS) r->jobs[r->job_count++] = SJ_TAGS;
    if (p & RP_STASH) r->jobs[r->job_count++] = SJ_STASH;
    if (p & RP_REMOTES) r->jobs[r->job_count++] = SJ_REMOTES;
    if (p & RP_IDENTITY) r->jobs[r->job_count++] = SJ_IDENTITY;
    if (p & RP_WORKTREES) r->jobs[r->job_count++] = SJ_WORKTREES;
    if ((p & RP_RECENT) && !(p & RP_BRANCHES)) r->jobs[r->job_count++] = SJ_RECENT;
    for (u32 i = 0; i < SJ_COUNT; ++i) r->ok[i] = true;

    HANDLE threads[REPO_SNAP_THREADS];
    u32 nt = 0;
    const u32 want = q->threads > REPO_SNAP_THREADS ? REPO_SNAP_THREADS : q->threads;
    while (nt + 1 < want && nt + 1 < r->job_count) {
        // Same reservation as a task worker: git_run / proc_run keep command lines and paths on the stack.
        threads[nt] = CreateThread(nullptr, 256 * 1024, snap_thread, r, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!threads[nt]) break;
        ++nt;
    }
    run_jobs(r);
    if (nt) WaitForMultipleObjects(nt, threads, TRUE, INFINITE);
    for (u32 i = 0; i < nt; ++i) CloseHandle(threads[i]);

    const bool open_ok = !q->open || r->ok[SJ_OPEN];
    bool ok = open_ok && r->status_ok && !stopped(r);
    if (!open_ok) {
        if (err) *err = r->err[SJ_OPEN];
    } else if (!r->status_ok) {
        if (err) *err = r->status_err;
    } else if (!ok) {
        err_set(err, "cancelled");
    }
    for (u32 i = 0; i < r->job_count && ok; ++i) {
        const u8 j = r->jobs[i];
        if (!r->ok[j] && !s->partial_error[0]) snprintf(s->partial_error, sizeof(s->partial_error), "%s", r->err[j].msg);
    }
    free(r);
    if (!ok) return false;

    const char* git_dir = q->open ? git_repo_str(q->open, q->open->git_dir) : q->git_dir;
    Err e = {};
    if (!git_repo_state_read(git_dir, &s->state, &e) && !s->partial_error[0])
        snprintf(s->partial_error, sizeof(s->partial_error), "%s", e.msg);
    s->our_stash = git_stash_find_ours(&s->stashes, git_status_str(&s->status, s->status.branch_head));
    // The HEAD branch's ahead / behind come from status (for-each-ref no longer walks every branch's history).
    if (s->refs.head < s->refs.branches.count) {
        GitBranch& b = s->refs.branches.data[s->refs.head];
        b.ahead = s->status.has_ab ? s->status.ahead : 0;
        b.behind = s->status.has_ab ? s->status.behind : 0;
    }
    char fetch_head[1100];
    snprintf(fetch_head, sizeof(fetch_head), "%s/FETCH_HEAD", git_dir);
    s->last_fetched = file_time_unix(fetch_head);
    s->built_at = timer_now();
    return true;
}

// ---- refresh gate / debounce -------------------------------------------------------------------------------------------

bool repo_gate_request(RepoRefreshGate* g, u32 parts) {
    if (g->in_flight) {
        g->pending = true;
        g->pending_parts |= parts;
        return false;
    }
    g->in_flight = true;
    return true;
}

bool repo_gate_done(RepoRefreshGate* g, u32* parts) {
    g->in_flight = false;
    if (!g->pending) return false;
    if (parts) *parts = g->pending_parts;
    g->pending = false;
    g->pending_parts = 0;
    g->in_flight = true;
    return true;
}

void repo_gate_reset(RepoRefreshGate* g) { *g = {}; }

void repo_debounce_event(RepoDebounce* d, f64 now) {
    d->last_event = now;
    d->armed = true;
}

bool repo_debounce_fire(RepoDebounce* d, f64 now, f64 quiet) {
    if (!d->armed || now - d->last_event < quiet) return false;
    d->armed = false;
    return true;
}

f64 repo_debounce_wait(const RepoDebounce* d, f64 now, f64 quiet) {
    if (!d->armed) return -1.0;
    const f64 w = d->last_event + quiet - now;
    return w > 0.0 ? w : 0.0;
}

// ---- watcher paths -------------------------------------------------------------------------------------------------------

// Case-insensitive compare of `s` (up to its end or a separator) with `word`.
static bool seg_is(const char* s, const char* word) {
    u32 i = 0;
    for (; word[i]; ++i)
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)word[i])) return false;
    return s[i] == 0 || s[i] == '/' || s[i] == '\\';
}

// `s` starts with the path `prefix` ('/' in prefix matches '/' or '\\'), case-insensitive; *rest = what follows.
static bool path_prefix(const char* s, const char* prefix, const char** rest) {
    u32 i = 0;
    for (; prefix[i]; ++i) {
        const char a = s[i], b = prefix[i];
        if (b == '/' ? (a != '/' && a != '\\') : tolower((unsigned char)a) != tolower((unsigned char)b)) return false;
    }
    *rest = s + i;
    return true;
}

// A file / folder of one worktree's own (at the top of the git dir for the main worktree, under worktrees/<name>/
// for a linked one); everything else in the git dir is shared.
static bool per_worktree(const char* r) {
    static const char* const names[] = { "HEAD", "index", "FETCH_HEAD", "ORIG_HEAD", "MERGE_HEAD", "CHERRY_PICK_HEAD",
                                         "REVERT_HEAD", "REBASE_HEAD", "AUTO_MERGE", "logs/HEAD" };
    const char* rest;
    for (const char* n : names)
        if (path_prefix(r, n, &rest) && !rest[0]) return true;
    static const char* const dirs[] = { "rebase-merge", "rebase-apply", "sequencer", "refs/bisect", "refs/worktree" };
    for (const char* d : dirs)
        if (path_prefix(r, d, &rest) && (!rest[0] || rest[0] == '/' || rest[0] == '\\')) return true;
    return false;
}

static u32 git_dir_parts(const char* r) {
    const u32 refs = RP_STATUS | RP_BRANCHES | RP_UNPUSHED;
    static const struct {
        const char* name;
        u32 parts;
    } files[] = {
        { "HEAD", refs | RP_RECENT | RP_WORKTREES },
        { "index", RP_STATUS },
        { "packed-refs", refs | RP_TAGS },
        { "config", refs | RP_REMOTES | RP_IDENTITY },
        { "FETCH_HEAD", RP_FILES },
        { "MERGE_HEAD", RP_FILES | RP_STATUS },
        { "CHERRY_PICK_HEAD", RP_FILES | RP_STATUS },
        { "REVERT_HEAD", RP_FILES | RP_STATUS },
        { "REBASE_HEAD", RP_FILES | RP_STATUS },
    };
    for (const auto& f : files)
        if (!_stricmp(r, f.name)) return f.parts;
    const char* rest;
    if (path_prefix(r, "refs/heads/", &rest) || path_prefix(r, "refs/remotes/", &rest)) return rest[0] ? refs : 0;
    if (path_prefix(r, "refs/tags/", &rest)) return rest[0] ? RP_TAGS : 0;
    if ((path_prefix(r, "refs/stash", &rest) || path_prefix(r, "logs/refs/stash", &rest)) && !rest[0]) return RP_STASH;
    if (path_prefix(r, "info/exclude", &rest) && !rest[0]) return RP_STATUS;
    static const char* const dirs[] = { "rebase-merge", "rebase-apply", "sequencer" };
    for (const char* d : dirs)
        if (seg_is(r, d)) return RP_FILES | RP_STATUS;
    return 0;
}

// The part after the first path segment of s ("" when there is none); *seg_len = the segment's length.
static const char* after_seg(const char* s, u32* seg_len) {
    u32 i = 0;
    while (s[i] && s[i] != '/' && s[i] != '\\') ++i;
    *seg_len = i;
    return s[i] ? s + i + 1 : s + i;
}

u32 repo_watch_parts_git(const char* rel, const char* own) {
    if (!rel || !rel[0]) return 0;
    if (!own) own = "";
    const size_t n = strlen(rel);
    if (n >= 5 && !_stricmp(rel + n - 5, ".lock")) return 0;
    const char* rest;
    if (path_prefix(rel, "worktrees", &rest)) {
        if (!rest[0]) return RP_WORKTREES;                  // the folder itself (first linked worktree / all gone)
        if (rest[0] != '/' && rest[0] != '\\') return git_dir_parts(rel);
        const char* name = rest + 1;
        u32 len;
        const char* in = after_seg(name, &len);
        if (!len) return 0;
        const bool ours = own[0] && strlen(own) == len && !_strnicmp(name, own, len);
        if (ours) return in[0] && per_worktree(in) ? git_dir_parts(in) : 0;
        // Another linked worktree: added / removed / moved / locked, or it switched branches.
        if (!in[0]) return RP_WORKTREES;
        if (!_stricmp(in, "HEAD")) return RP_BRANCHES | RP_WORKTREES;
        if (!_stricmp(in, "locked") || !_stricmp(in, "gitdir")) return RP_WORKTREES;
        return 0;
    }
    if (own[0] && per_worktree(rel)) return !_stricmp(rel, "HEAD") ? RP_BRANCHES | RP_WORKTREES : 0;  // the main one's
    return git_dir_parts(rel);
}

bool repo_path_under(const char* path, const char* dir) {
    if (!path || !dir || !dir[0]) return false;
    u32 n = (u32)strlen(dir);
    while (n && (dir[n - 1] == '/' || dir[n - 1] == '\\')) --n;
    for (u32 i = 0; i < n; ++i) {
        const char a = path[i], b = dir[i];
        if (!a) return false;
        const bool sa = a == '/' || a == '\\', sb = b == '/' || b == '\\';
        if (sa != sb || (!sa && tolower((unsigned char)a) != tolower((unsigned char)b))) return false;
    }
    return !path[n] || path[n] == '/' || path[n] == '\\';
}

bool repo_worktree_own(const char* git_dir, const char* common_dir, char* out, u32 cap) {
    if (!cap) return false;
    out[0] = 0;
    if (!repo_path_under(git_dir, common_dir)) return true;
    u32 cn = (u32)strlen(common_dir);
    while (cn && (common_dir[cn - 1] == '/' || common_dir[cn - 1] == '\\')) --cn;
    const char* rest;
    if (!path_prefix(git_dir + cn, "/worktrees/", &rest)) return true;
    u32 len;
    const char* tail = after_seg(rest, &len);
    while (*tail == '/' || *tail == '\\') ++tail;
    if (!len || tail[0]) return true;                       // not exactly worktrees/<name>
    if (len >= cap) return false;
    memcpy(out, rest, len);
    out[len] = 0;
    return true;
}

u32 repo_watch_parts(const char* rel) {
    if (!rel || !rel[0]) return 0;
    const size_t n = strlen(rel);
    if (n >= 5 && !_stricmp(rel + n - 5, ".lock")) return 0;
    // Nested repositories / submodules: their .git internals never matter (their working files do).
    for (const char* p = rel; *p; ++p) {
        const bool start = p == rel || p[-1] == '/' || p[-1] == '\\';
        if (!start || !seg_is(p, ".git")) continue;
        if (p != rel) return 0;
        const char* r = p[4] ? p + 5 : p + 4;      // after ".git/"
        if (!r[0]) return 0;                        // the .git directory itself
        return repo_watch_parts_git(r, "");
    }
    return RP_STATUS;
}
