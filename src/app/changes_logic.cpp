#include "app/changes_logic.h"
#include "core/file.h"
#include "git/config.h"
#include "git/log.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- selection store ------------------------------------------------------------------------------------------

static void file_release(ChgFile* f) {
    if (f->diff) {
        diff_file_free(f->diff);
        free(f->diff);
        f->diff = nullptr;
    }
    diff_sel_free(&f->sel);
}

void chg_free(ChgSet* s) {
    for (u32 i = 0; i < s->files.count; ++i) file_release(&s->files.data[i]);
    vec_free(&s->files);
    vec_free(&s->text);
    hm_free(&s->index);
}

i32 chg_find(const ChgSet* s, const char* path) {
    u32 i;
    if (!path || !hm_get(&s->index, hash64_str(path), &i) || i >= s->files.count) return -1;
    return strcmp(chg_path(s, i), path) == 0 ? (i32)i : -1;
}

u8 chg_status_of(const GitStatusEntry* e) {
    switch (e->kind) {
        case GSK_UNTRACKED: return DFS_UNTRACKED;
        case GSK_UNMERGED: return DFS_CONFLICTED;
        case GSK_RENAME: return DFS_RENAMED;
        case GSK_COPY: return DFS_COPIED;
        default: break;
    }
    if (e->index_state == GFS_ADDED) return DFS_ADDED;
    if (e->index_state == GFS_DELETED || e->worktree_state == GFS_DELETED) return DFS_DELETED;
    if (e->index_state == GFS_TYPECHANGE || e->worktree_state == GFS_TYPECHANGE) return DFS_TYPECHANGE;
    return DFS_MODIFIED;
}

void chg_sync(ChgSet* s, const GitStatus* st) {
    ChgSet n = {};
    vec_reserve(&n.files, st->entries.count);
    for (u32 i = 0; i < st->entries.count; ++i) {
        const GitStatusEntry& e = st->entries.data[i];
        const char* path = git_status_str(st, e.path);
        ChgFile f = {};
        f.path = git_text_add_str(&n.text, path);
        if (e.orig_path) f.old_path = git_text_add_str(&n.text, git_status_str(st, e.orig_path));
        f.status = chg_status_of(&e);
        f.conflicted = e.kind == GSK_UNMERGED;
        f.state = DSS_ALL;
        const i32 o = chg_find(s, path);
        if (o >= 0) {
            ChgFile* of = &s->files.data[o];
            f.state = of->state;
            f.marked = of->marked;
            f.unlimited = of->unlimited;
            if (of->status == f.status) {       // same kind of change: the diff may still be current
                f.diff = of->diff;
                f.sel = of->sel;
                f.hash = of->hash;
                f.seq = of->seq;
                f.gen = of->gen;
                of->diff = nullptr;
                of->sel = {};
            } else if (f.state == DSS_PARTIAL) {
                f.state = DSS_ALL;
            }
        }
        if (!vec_push(&n.files, f)) {
            file_release(&f);
            continue;
        }
        hm_put(&n.index, hash64_str(path), n.files.count - 1);
    }
    chg_free(s);
    *s = n;
}

static u64 mix(u64 h, u64 v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

u64 chg_diff_hash(const DiffFile* f) {
    u64 h = hash64(f->text.data, f->text.count);
    h = mix(h, ((u64)f->status << 8) | ((u64)f->binary << 1) | (u64)f->too_large | ((u64)f->submodule << 2));
    h = mix(h, ((u64)f->old_mode << 32) | f->new_mode);
    h = mix(h, f->lines.count);
    for (u32 i = 0; i < f->lines.count; ++i) {
        const DiffLine& l = f->lines.data[i];
        h = mix(h, ((u64)l.kind << 56) ^ ((u64)l.old_no << 28) ^ l.new_no);
        h = mix(h, ((u64)l.text << 32) | l.len);
    }
    return h;
}

static const char* line_bytes(const DiffFile* f, u32 i, u32* len) {
    const DiffLine& l = f->lines.data[i];
    if (l.text >= f->text.count) { *len = 0; return ""; }
    *len = l.len <= f->text.count - l.text ? l.len : f->text.count - l.text;
    return f->text.data + l.text;
}

// Key of a change line: removed lines by (old line number, text), added lines by (text, n-th occurrence of that text).
static u64 line_key(const DiffFile* f, u32 i, HashMap* occ) {
    u32 len;
    const char* s = line_bytes(f, i, &len);
    const u64 th = hash64(s, len);
    u64 k;
    if (f->lines.data[i].kind == DL_DEL) {
        k = mix(th, 0xD1B54A32D192ED03ull ^ f->lines.data[i].old_no);
    } else {
        u32 n = 0;
        hm_get(occ, th, &n);
        hm_put(occ, th, n + 1);
        k = mix(th ^ 0xC2B2AE3D27D4EB4Full, (u64)n + 1);
    }
    return k == HM_EMPTY ? k - 1 : k;
}

void chg_remap(const DiffFile* old_f, const DiffSelection* old_sel, const DiffFile* new_f, DiffSelection* out) {
    diff_sel_init(out, new_f, false);
    const u32 total = diff_sel_selectable(old_f), on = diff_sel_count(old_sel, old_f);
    const bool dflt = total == 0 || on * 2 >= total;
    HashMap keys = {}, occ = {};
    for (u32 i = 0; i < old_f->lines.count; ++i) {
        const u8 k = old_f->lines.data[i].kind;
        if (k == DL_ADD || k == DL_DEL) hm_put(&keys, line_key(old_f, i, &occ), i);
    }
    hm_clear(&occ);
    for (u32 j = 0; j < new_f->lines.count; ++j) {
        const u8 k = new_f->lines.data[j].kind;
        if (k != DL_ADD && k != DL_DEL) continue;
        u32 oi;
        bool v = dflt;
        if (hm_get(&keys, line_key(new_f, j, &occ), &oi) && oi < old_f->lines.count && old_f->lines.data[oi].kind == k) {
            u32 la, lb;
            const char* a = line_bytes(old_f, oi, &la);
            const char* b = line_bytes(new_f, j, &lb);
            if (la == lb && !memcmp(a, b, la)) v = diff_sel_get(old_sel, oi);
        }
        diff_sel_set(out, new_f, j, v);
    }
    hm_free(&keys);
    hm_free(&occ);
}

static void update_state(ChgFile* f) {
    if (f->diff && diff_sel_selectable(f->diff)) f->state = (u8)diff_sel_state(&f->sel, f->diff);
    else if (f->state == DSS_PARTIAL) f->state = DSS_ALL;
}

bool chg_adopt_diff(ChgSet* s, u32 i, DiffFile* fresh) {
    if (i >= s->files.count || !fresh) {
        if (fresh) { diff_file_free(fresh); free(fresh); }
        return false;
    }
    ChgFile* f = &s->files.data[i];
    const u64 h = chg_diff_hash(fresh);
    if (f->diff && f->hash == h) {
        diff_file_free(fresh);
        free(fresh);
        return false;
    }
    DiffSelection ns = {};
    bool changed = false;
    if (f->diff && f->state == DSS_PARTIAL) {
        chg_remap(f->diff, &f->sel, fresh, &ns);
        changed = true;
    } else {
        diff_sel_init(&ns, fresh, f->state != DSS_NONE);
    }
    file_release(f);
    f->diff = fresh;
    f->sel = ns;
    f->hash = h;
    update_state(f);
    return changed;
}

void chg_drop_diff(ChgSet* s, u32 i) {
    if (i < s->files.count) file_release(&s->files.data[i]);
}

u8 chg_check(const ChgSet* s, u32 i) {
    if (i >= s->files.count) return 0;
    const u8 st = s->files.data[i].state;
    return st == DSS_ALL ? 1 : st == DSS_PARTIAL ? 2 : 0;
}

u8 chg_header_check(const ChgSet* s) {
    u32 all = 0, none = 0;
    for (u32 i = 0; i < s->files.count; ++i) {
        const u8 st = s->files.data[i].state;
        if (st == DSS_ALL) ++all;
        else if (st == DSS_NONE) ++none;
    }
    if (!s->files.count || none == s->files.count) return 0;
    return all == s->files.count ? 1 : 2;
}

void chg_set_included(ChgSet* s, u32 i, bool on) {
    if (i >= s->files.count) return;
    ChgFile* f = &s->files.data[i];
    f->state = on ? DSS_ALL : DSS_NONE;
    if (f->diff) diff_sel_set_all(&f->sel, f->diff, on);
}

void chg_toggle(ChgSet* s, u32 i) {
    if (i < s->files.count) chg_set_included(s, i, s->files.data[i].state != DSS_ALL);
}

void chg_set_all(ChgSet* s, bool on) {
    for (u32 i = 0; i < s->files.count; ++i) chg_set_included(s, i, on);
}

void chg_set_line(ChgSet* s, u32 i, u32 line, bool on) {
    if (i >= s->files.count || !s->files.data[i].diff) return;
    ChgFile* f = &s->files.data[i];
    diff_sel_set(&f->sel, f->diff, line, on);
    update_state(f);
}

void chg_toggle_hunk(ChgSet* s, u32 i, u32 hunk) {
    if (i >= s->files.count || !s->files.data[i].diff) return;
    ChgFile* f = &s->files.data[i];
    diff_sel_toggle_hunk(&f->sel, f->diff, hunk);
    update_state(f);
}

u32 chg_included_count(const ChgSet* s) {
    u32 n = 0;
    for (u32 i = 0; i < s->files.count; ++i) n += s->files.data[i].state != DSS_NONE;
    return n;
}

u32 chg_marked_count(const ChgSet* s) {
    u32 n = 0;
    for (u32 i = 0; i < s->files.count; ++i) n += s->files.data[i].marked;
    return n;
}

// ---- commit -------------------------------------------------------------------------------------------------

static void trim_span(const char* s, const char** b, const char** e) {
    const char* p = s ? s : "";
    const char* q = p + strlen(p);
    while (p < q && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    while (q > p && (q[-1] == ' ' || q[-1] == '\t' || q[-1] == '\r' || q[-1] == '\n')) --q;
    *b = p;
    *e = q;
}

static void text_put(Vec<char>* t, const char* s, u32 n) {
    if (!n || !vec_reserve(t, t->count + n + 1)) return;
    memcpy(t->data + t->count, s, n);
    t->count += n;
}

// "Name <email>": something before '<', an '@' inside, '>' last.
static bool coauthor_ok(const char* b, const char* e) {
    const char* lt = (const char*)memchr(b, '<', (size_t)(e - b));
    if (!lt || lt == b || e[-1] != '>' || e - lt < 4) return false;
    return memchr(lt, '@', (size_t)(e - lt)) != nullptr && memchr(lt + 1, '<', (size_t)(e - lt - 1)) == nullptr;
}

// Calls fn(begin, end) for every trimmed non-empty line.
template <class Fn> static void each_line(const char* s, Fn fn) {
    if (!s) return;
    while (*s) {
        const char* e = s;
        while (*e && *e != '\n') ++e;
        const char *b, *t;
        const char* q = s;
        while (q < e && (*q == ' ' || *q == '\t' || *q == '\r')) ++q;
        b = q;
        t = e;
        while (t > b && (t[-1] == ' ' || t[-1] == '\t' || t[-1] == '\r')) --t;
        if (t > b) fn(b, t);
        s = *e ? e + 1 : e;
    }
}

u32 chg_coauthors_check(const char* lines, char* bad, u32 cap) {
    u32 n = 0;
    if (bad && cap) bad[0] = 0;
    each_line(lines, [&](const char* b, const char* e) {
        if (coauthor_ok(b, e)) ++n;
        else if (bad && cap && !bad[0]) snprintf(bad, cap, "%.*s", (int)(e - b), b);
    });
    return n;
}

void chg_message_split(const char* message, char* summary, u32 scap, char* description, u32 dcap) {
    const char* p = message ? message : "";
    while (*p == '\n' || *p == '\r') ++p;
    const char* e = p;
    while (*e && *e != '\n') ++e;
    const char* se = e;
    while (se > p && (se[-1] == '\r' || se[-1] == ' ')) --se;
    snprintf(summary, scap, "%.*s", (int)(se - p), p);
    const char *b, *t;
    trim_span(e, &b, &t);
    snprintf(description, dcap, "%.*s", (int)(t - b), b);
}

ChgCommitReq* chg_commit_req(const ChgSet* s, const char* repo, const char* summary, const char* description,
                             const char* coauthor_lines, bool amend) {
    ChgCommitReq* r = (ChgCommitReq*)calloc(1, sizeof(ChgCommitReq));
    if (!r) return nullptr;
    snprintf(r->repo, sizeof(r->repo), "%s", repo ? repo : "");
    r->amend = amend;
    for (u32 i = 0; i < s->files.count; ++i) {
        const ChgFile& f = s->files.data[i];
        ChgCommitFile c = {};
        c.path = git_text_add_str(&r->text, chg_str(s, f.path));
        c.old_path = f.old_path ? git_text_add_str(&r->text, chg_str(s, f.old_path)) : 0;
        c.state = f.state;
        c.untracked = f.status == DFS_UNTRACKED;
        if (f.state == DSS_PARTIAL && f.diff) {
            c.hash = f.hash;
            c.line_count = f.sel.line_count;
            c.bits_first = r->bits.count;
            c.bits_count = f.sel.bits.count;
            for (u32 b = 0; b < f.sel.bits.count; ++b) vec_push(&r->bits, f.sel.bits.data[b]);
        } else if (f.state == DSS_PARTIAL) {
            c.state = DSS_ALL;
        }
        vec_push(&r->files, c);
    }
    // Message: summary, blank line, description.
    Vec<char> m = {};
    const char *b, *e;
    trim_span(summary, &b, &e);
    text_put(&m, b, (u32)(e - b));
    trim_span(description, &b, &e);
    if (e > b) {
        text_put(&m, "\n\n", 2);
        text_put(&m, b, (u32)(e - b));
    }
    r->message = git_text_add(&r->text, m.data ? m.data : "", m.count);
    vec_free(&m);
    each_line(coauthor_lines, [&](const char* lb, const char* le) {
        if (coauthor_ok(lb, le)) vec_push(&r->coauthors, git_text_add(&r->text, lb, (u32)(le - lb)));
    });
    return r;
}

void chg_commit_req_free(ChgCommitReq* r) {
    if (!r) return;
    vec_free(&r->files);
    vec_free(&r->bits);
    vec_free(&r->text);
    vec_free(&r->coauthors);
    free(r);
}

static bool load_worktree_diff(const char* repo, const char* path, const char* old_path, bool untracked, DiffFile* out,
                               Err* err) {
    DiffOpts o = {};
    o.context = -1;
    return untracked ? git_diff_untracked(repo, path, &o, out, err)
                     : git_diff_worktree(repo, path, old_path && old_path[0] ? old_path : nullptr, &o, out, err);
}

bool chg_commit_run(const ChgCommitReq* r, ChgCommitResult* out, Err* err) {
    *out = {};
    const char* text = r->text.data;
    auto str = [&](u32 off) { return off < r->text.count ? text + off : ""; };
    u32 partial = 0;
    for (u32 i = 0; i < r->files.count; ++i) partial += r->files.data[i].state == DSS_PARTIAL;
    DiffFile* diffs = partial ? (DiffFile*)calloc(partial, sizeof(DiffFile)) : nullptr;
    DiffSelection* sels = partial ? (DiffSelection*)calloc(partial, sizeof(DiffSelection)) : nullptr;
    GitIndexEntry* entries = r->files.count ? (GitIndexEntry*)calloc(r->files.count, sizeof(GitIndexEntry)) : nullptr;
    bool ok = (!partial || (diffs && sels)) && (!r->files.count || entries);
    if (!ok) err_set(err, "out of memory");
    u32 p = 0;
    for (u32 i = 0; ok && i < r->files.count; ++i) {
        const ChgCommitFile& f = r->files.data[i];
        GitIndexEntry& e = entries[i];
        e.path = str(f.path);
        e.old_path = f.old_path ? str(f.old_path) : nullptr;
        e.state = f.state;
        if (f.state != DSS_PARTIAL) continue;
        DiffFile* d = &diffs[p];
        DiffSelection* s = &sels[p];
        ++p;
        ok = load_worktree_diff(r->repo, e.path, e.old_path, f.untracked, d, err);
        if (!ok) break;
        if (chg_diff_hash(d) != f.hash || d->lines.count != f.line_count || f.bits_first + f.bits_count > r->bits.count) {
            out->stale = true;
            snprintf(out->stale_path, sizeof(out->stale_path), "%s", e.path);
            err_set(err, "%s changed after its lines were selected. Check the selected lines and commit again.", e.path);
            ok = false;
            break;
        }
        for (u32 b = 0; b < f.bits_count; ++b) vec_push(&s->bits, r->bits.data[f.bits_first + b]);
        s->line_count = f.line_count;
        e.diff = d;
        e.sel = s;
    }
    if (ok) ok = git_index_prepare_commit(r->repo, entries, r->files.count, err);
    if (ok) {
        Vec<const char*> co = {};
        for (u32 i = 0; i < r->coauthors.count; ++i) vec_push(&co, str(r->coauthors.data[i]));
        GitCommitOpts o = {};
        o.message = str(r->message);
        o.coauthors = co.data;
        o.coauthor_count = co.count;
        o.amend = r->amend;
        GitCommitResult res = {};
        ok = git_commit_create(r->repo, &o, &res, err);
        if (ok) snprintf(out->sha, sizeof(out->sha), "%s", res.sha);
        else out->identity_missing = git_identity_missing(err);
        vec_free(&co);
    }
    for (u32 i = 0; i < p; ++i) {
        diff_file_free(&diffs[i]);
        diff_sel_free(&sels[i]);
    }
    free(diffs);
    free(sels);
    free(entries);
    return ok;
}

// ---- discard / ignore -------------------------------------------------------------------------------------------

ChgDiscardReq* chg_discard_req(const char* repo) {
    ChgDiscardReq* r = (ChgDiscardReq*)calloc(1, sizeof(ChgDiscardReq));
    if (r) snprintf(r->repo, sizeof(r->repo), "%s", repo ? repo : "");
    return r;
}

void chg_discard_add(ChgDiscardReq* r, const char* path, const char* old_path, u8 status) {
    ChgDiscardItem f = {};
    f.path = git_text_add_str(&r->text, path);
    f.old_path = old_path && old_path[0] ? git_text_add_str(&r->text, old_path) : 0;
    f.status = status;
    vec_push(&r->files, f);
}

void chg_discard_req_free(ChgDiscardReq* r) {
    if (!r) return;
    vec_free(&r->files);
    vec_free(&r->text);
    vec_free(&r->not_recycled);
    free(r);
}

static bool recycles(u8 status) {
    return status == DFS_UNTRACKED || status == DFS_ADDED || status == DFS_RENAMED || status == DFS_COPIED;
}

bool chg_discard_recycles(const ChgDiscardReq* r) {
    for (u32 i = 0; i < r->files.count; ++i)
        if (recycles(r->files.data[i].status)) return true;
    return false;
}

bool chg_recycle_available(const char* repo) {
    wchar_t w[2048], full[2048];
    if (!repo || !wide_from_utf8(w, ARRAY_COUNT(w), repo)) return false;
    const DWORD n = GetFullPathNameW(w, ARRAY_COUNT(full), full, nullptr);
    if (!n || n >= ARRAY_COUNT(full)) return false;
    if (full[0] == L'\\' && full[1] == L'\\') return false;     // UNC share
    if (!full[0] || full[1] != L':') return false;
    const wchar_t root[4] = { full[0], L':', L'\\', 0 };
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

// The user agreed to delete files that can't go to the Recycle Bin: removes the working files of the recycle kinds.
static bool delete_permanently(const char* repo, const GitDiscardFile* files, u32 count, Err* err) {
    for (u32 i = 0; i < count; ++i) {
        if (!recycles(files[i].status)) continue;
        if (!diff_path_ok(files[i].path)) {
            err_set(err, "refusing to delete %s", files[i].path);
            return false;
        }
        char full[4096];
        snprintf(full, sizeof(full), "%s/%s", repo, files[i].path);
        wchar_t w[4096];
        if (!wide_from_utf8(w, ARRAY_COUNT(w), full)) {
            err_set(err, "path too long: %s", files[i].path);
            return false;
        }
        for (wchar_t* c = w; *c; ++c)
            if (*c == L'/') *c = L'\\';
        const DWORD a = GetFileAttributesW(w);
        if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(w, a & ~FILE_ATTRIBUTE_READONLY);
        if (!DeleteFileW(w)) {
            err_set(err, "could not delete %s (error %lu)", files[i].path, GetLastError());
            return false;
        }
    }
    return true;
}

// Recycle-kind files to the Recycle Bin without any permanent delete; false when some can't go there (listed in r).
static bool recycle_first(ChgDiscardReq* r, const GitDiscardFile* files, u32 count, Err* err) {
    Vec<const char*> paths = {};
    Vec<u32> which = {}, refused = {};
    for (u32 i = 0; i < count; ++i)
        if (recycles(files[i].status)) {
            vec_push(&paths, files[i].path);
            vec_push(&which, i);
        }
    bool ok = git_recycle_paths_ex(r->repo, paths.data, paths.count, nullptr, &refused, err);
    if (ok && refused.count) {
        for (u32 k = 0; k < refused.count; ++k)
            if (refused.data[k] < which.count) vec_push(&r->not_recycled, which.data[refused.data[k]]);
        err_set(err, "%u file%s can't be moved to the Recycle Bin.", refused.count, refused.count == 1 ? "" : "s");
        ok = false;
    }
    vec_free(&paths);
    vec_free(&which);
    vec_free(&refused);
    return ok;
}

bool chg_discard_run(ChgDiscardReq* r, Err* err) {
    r->not_recycled.count = 0;
    Vec<GitDiscardFile> files = {};
    for (u32 i = 0; i < r->files.count; ++i) {
        const ChgDiscardItem& it = r->files.data[i];
        GitDiscardFile f = {};
        f.path = git_text_get(&r->text, it.path);
        f.old_path = it.old_path ? git_text_get(&r->text, it.old_path) : nullptr;
        f.status = it.status;
        vec_push(&files, f);
    }
    bool ok = r->permanent ? delete_permanently(r->repo, files.data, files.count, err) : recycle_first(r, files.data, files.count, err);
    if (ok) ok = git_discard_files(r->repo, files.data, files.count, err);
    vec_free(&files);
    return ok;
}

bool chg_discard_lines_run(const ChgDiscardLinesReq* r, bool* stale, Err* err) {
    *stale = false;
    DiffFile d = {};
    bool ok = load_worktree_diff(r->repo, r->path, r->old_path, r->untracked, &d, err);
    if (ok && (chg_diff_hash(&d) != r->hash || d.lines.count != r->line_count)) {
        *stale = true;
        err_set(err, "%s changed after its lines were selected. Check the lines and try again.", r->path);
        ok = false;
    }
    if (ok) {
        DiffSelection s = {};
        for (u32 b = 0; b < r->bits.count; ++b) vec_push(&s.bits, r->bits.data[b]);
        s.line_count = r->line_count;
        ok = git_discard_lines(r->repo, &d, &s, err);
        diff_sel_free(&s);
    }
    diff_file_free(&d);
    return ok;
}

bool chg_ignore_pattern(const char* path, bool by_extension, char* out, u32 cap) {
    if (!path || !path[0] || !cap) return false;
    if (!by_extension) return git_ignore_pattern_for_path(path, out, cap);
    const char* name = strrchr(path, '/');
    name = name ? name + 1 : path;
    const char* dot = strrchr(name, '.');
    if (!dot || dot == name || !dot[1]) return false;
    u32 n = 0;
    auto put = [&](char c) {
        if (n + 1 < cap) out[n] = c;
        ++n;
    };
    put('*');
    for (const char* p = dot; *p; ++p) {
        if (*p == '*' || *p == '?' || *p == '[' || *p == '\\') put('\\');
        put(*p);
    }
    out[n < cap ? n : cap - 1] = 0;
    return n < cap;
}

bool chg_ignore_run(const char* repo, const char* const* paths, u32 count, bool by_extension, Err* err) {
    Vec<char> text = {};
    Vec<u32> offs = {};
    for (u32 i = 0; i < count; ++i) {
        char pat[2048];
        if (!chg_ignore_pattern(paths[i], by_extension, pat, sizeof(pat))) continue;
        vec_push(&offs, git_text_add_str(&text, pat));
    }
    Vec<const char*> list = {};
    for (u32 i = 0; i < offs.count; ++i) vec_push(&list, git_text_get(&text, offs.data[i]));
    const bool ok = list.count ? git_ignore_append(repo, list.data, list.count, err) : true;
    vec_free(&list);
    vec_free(&offs);
    vec_free(&text);
    return ok;
}

// ---- stash / undo / identity -----------------------------------------------------------------------------------

bool chg_stash_run(const ChgStashReq* r, GitOpResult* out, Err* err) {
    *out = {};
    const char* sha = r->sha[0] ? r->sha : nullptr;
    switch (r->op) {
        case CHG_STASH_POP: return r->index >= 0 && git_stash_pop(r->repo, (u32)r->index, sha, out, err);
        case CHG_STASH_DROP: return r->index >= 0 && git_stash_drop(r->repo, (u32)r->index, sha, out, err);
        default: break;
    }
    if (!r->branch[0]) {
        err_set(err, "Changes can only be stashed on a branch.");
        return false;
    }
    if (r->index >= 0 && !git_stash_drop(r->repo, (u32)r->index, sha, out, err)) return false;
    char msg[600];
    snprintf(msg, sizeof(msg), "%s%s", GIT_STASH_MARKER, r->branch);
    GitStashPushOpts o = {};
    o.message = msg;
    o.include_untracked = true;
    return git_stash_push(r->repo, &o, out, err);
}

bool chg_stash_file_diff(const char* repo, const GitStashFiles* sf, u32 i, const DiffOpts* opts, DiffFile* out, Err* err) {
    if (i >= sf->files.count) {
        err_set(err, "no such file in the stash");
        return false;
    }
    const GitStashFile& f = sf->files.data[i];
    const char* path = git_stash_files_str(sf, f.path);
    const char* old_path = git_stash_files_str(sf, f.old_path);
    if (f.untracked) return git_diff_revs(repo, nullptr, sf->untracked_sha, path, nullptr, opts, out, err);
    char base[80];
    snprintf(base, sizeof(base), "%s^1", sf->sha);
    return git_diff_revs(repo, base, sf->sha, path, old_path[0] && strcmp(old_path, path) ? old_path : nullptr, opts, out, err);
}

bool chg_undo_run(const char* repo, GitCommitUndo* out, Err* err) { return git_commit_undo(repo, out, err); }

bool chg_head_message(const char* repo, Vec<char>* out, Err* err) {
    out->count = 0;
    GitLogOpts o;
    o.max_count = 1;
    o.full_message = true;
    GitLog l = {};
    const bool ok = git_log(repo, &o, &l, err);
    const char* m = ok && l.commits.count ? git_log_str(&l, l.commits.data[0].message) : "";
    text_put(out, m, (u32)strlen(m));
    vec_push(out, '\0');
    --out->count;
    git_log_free(&l);
    return ok;
}

bool chg_identity_set(const char* repo, bool global, const char* name, const char* email, Err* err) {
    const char *nb, *ne, *eb, *ee;
    trim_span(name, &nb, &ne);
    trim_span(email, &eb, &ee);
    if (ne == nb || ee == eb) {
        err_set(err, "Enter both a name and an email.");
        return false;
    }
    char n[512], e[512];
    snprintf(n, sizeof(n), "%.*s", (int)(ne - nb), nb);
    snprintf(e, sizeof(e), "%.*s", (int)(ee - eb), eb);
    const u8 scope = global ? GIT_CONFIG_GLOBAL : GIT_CONFIG_LOCAL;
    return git_config_set(repo, scope, "user.name", n, err) && git_config_set(repo, scope, "user.email", e, err);
}
