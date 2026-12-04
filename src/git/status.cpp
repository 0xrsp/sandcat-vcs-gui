#include "git/status.h"
#include "core/file.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

u8 git_file_state(char c) {
    switch (c) {
    case '.': return GFS_UNMODIFIED;
    case 'M': return GFS_MODIFIED;
    case 'T': return GFS_TYPECHANGE;
    case 'A': return GFS_ADDED;
    case 'D': return GFS_DELETED;
    case 'R': return GFS_RENAMED;
    case 'C': return GFS_COPIED;
    case 'U': return GFS_UNMERGED;
    case '?': return GFS_UNTRACKED;
    case '!': return GFS_IGNORED;
    default: return GFS_UNKNOWN;
    }
}

u8 git_conflict_kind(char x, char y) {
    if (x == 'D' && y == 'D') return GCK_BOTH_DELETED;
    if (x == 'A' && y == 'U') return GCK_ADDED_BY_US;
    if (x == 'U' && y == 'D') return GCK_DELETED_BY_THEM;
    if (x == 'U' && y == 'A') return GCK_ADDED_BY_THEM;
    if (x == 'D' && y == 'U') return GCK_DELETED_BY_US;
    if (x == 'A' && y == 'A') return GCK_BOTH_ADDED;
    if (x == 'U' && y == 'U') return GCK_BOTH_MODIFIED;
    return GCK_NONE;
}

const char* git_conflict_kind_name(u8 kind) {
    switch (kind) {
    case GCK_BOTH_DELETED: return "both deleted";
    case GCK_ADDED_BY_US: return "added by us";
    case GCK_DELETED_BY_THEM: return "deleted by them";
    case GCK_ADDED_BY_THEM: return "added by them";
    case GCK_DELETED_BY_US: return "deleted by us";
    case GCK_BOTH_ADDED: return "both added";
    case GCK_BOTH_MODIFIED: return "both modified";
    default: return "";
    }
}

namespace {

struct StTok {
    const char* s;
    u32 len;
};

// Splits the first `n` space-separated fields of rec[0..len); the remainder (after one space) goes to *rest.
bool split_fields(const char* rec, u32 len, StTok* f, u32 n, StTok* rest) {
    u32 i = 0;
    for (u32 k = 0; k < n; ++k) {
        const u32 b = i;
        while (i < len && rec[i] != ' ') ++i;
        if (i == b || i >= len) return false;        // empty field, or no room for what follows
        f[k] = { rec + b, i - b };
        ++i;
    }
    *rest = { rec + i, len - i };
    return true;
}

bool tok_is(StTok t, const char* s) { return t.len == strlen(s) && !memcmp(t.s, s, t.len); }

bool parse_octal(StTok t, u32* out) {
    if (!t.len || t.len > 7) return false;
    u32 v = 0;
    for (u32 i = 0; i < t.len; ++i) {
        if (t.s[i] < '0' || t.s[i] > '7') return false;
        v = v * 8 + (u32)(t.s[i] - '0');
    }
    *out = v;
    return true;
}

bool parse_dec(const char* s, u32 len, u32* out) {
    if (!len || len > 9) return false;
    u32 v = 0;
    for (u32 i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (u32)(s[i] - '0');
    }
    *out = v;
    return true;
}

bool is_hex(StTok t) {
    if (t.len < 4 || t.len > 64) return false;
    for (u32 i = 0; i < t.len; ++i) {
        const char c = t.s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool parse_xy(StTok t, GitStatusEntry* e) {
    if (t.len != 2) return false;
    e->x = t.s[0];
    e->y = t.s[1];
    e->index_state = git_file_state(e->x);
    e->worktree_state = git_file_state(e->y);
    return true;
}

// "N..." or "S<c><m><u>"
bool parse_sub(StTok t, GitStatusEntry* e) {
    if (t.len != 4) return false;
    if (t.s[0] == 'N') return true;
    if (t.s[0] != 'S') return false;
    e->submodule = true;
    e->sub_commit_changed = t.s[1] == 'C';
    e->sub_modified = t.s[2] == 'M';
    e->sub_untracked = t.s[3] == 'U';
    return true;
}

void parse_header(const char* rec, u32 len, GitStatus* out) {
    StTok f[2], rest;
    if (!split_fields(rec, len, f, 2, &rest) || !rest.len) return;     // f[0] = "#"
    if (tok_is(f[1], "branch.oid")) {
        if (tok_is(rest, "(initial)")) out->initial = true;
        else out->branch_oid = git_text_add(&out->text, rest.s, rest.len);
    } else if (tok_is(f[1], "branch.head")) {
        if (tok_is(rest, "(detached)")) out->detached = true;
        else out->branch_head = git_text_add(&out->text, rest.s, rest.len);
    } else if (tok_is(f[1], "branch.upstream")) {
        out->upstream = git_text_add(&out->text, rest.s, rest.len);
    } else if (tok_is(f[1], "branch.ab")) {
        // "+A -B"
        u32 sp = 0;
        while (sp < rest.len && rest.s[sp] != ' ') ++sp;
        if (sp + 1 < rest.len && rest.s[0] == '+' && rest.s[sp + 1] == '-' &&
            parse_dec(rest.s + 1, sp - 1, &out->ahead) && parse_dec(rest.s + sp + 2, rest.len - sp - 2, &out->behind))
            out->has_ab = true;
    }
}

bool parse_ordinary(const char* rec, u32 len, GitStatusEntry* e, GitStatus* out) {
    // 1 XY sub mH mI mW hH hI path
    StTok f[8], path;
    if (!split_fields(rec, len, f, 8, &path) || !path.len) return false;
    if (!parse_xy(f[1], e) || !parse_sub(f[2], e)) return false;
    if (!parse_octal(f[3], &e->mode_head) || !parse_octal(f[4], &e->mode_index) || !parse_octal(f[5], &e->mode_worktree))
        return false;
    if (!is_hex(f[6]) || !is_hex(f[7])) return false;
    e->kind = GSK_ORDINARY;
    e->oid_head = git_text_add(&out->text, f[6].s, f[6].len);
    e->oid_index = git_text_add(&out->text, f[7].s, f[7].len);
    e->path = git_text_add(&out->text, path.s, path.len);
    return true;
}

bool parse_rename(const char* rec, u32 len, const char* orig, u32 orig_len, GitStatusEntry* e, GitStatus* out) {
    // 2 XY sub mH mI mW hH hI Xscore path \0 origPath
    StTok f[9], path;
    if (!split_fields(rec, len, f, 9, &path) || !path.len || !orig_len) return false;
    if (!parse_xy(f[1], e) || !parse_sub(f[2], e)) return false;
    if (!parse_octal(f[3], &e->mode_head) || !parse_octal(f[4], &e->mode_index) || !parse_octal(f[5], &e->mode_worktree))
        return false;
    if (!is_hex(f[6]) || !is_hex(f[7])) return false;
    u32 score = 0;
    if (f[8].len < 2 || (f[8].s[0] != 'R' && f[8].s[0] != 'C') || !parse_dec(f[8].s + 1, f[8].len - 1, &score) || score > 100)
        return false;
    e->kind = f[8].s[0] == 'R' ? GSK_RENAME : GSK_COPY;
    e->score = (u8)score;
    e->oid_head = git_text_add(&out->text, f[6].s, f[6].len);
    e->oid_index = git_text_add(&out->text, f[7].s, f[7].len);
    e->path = git_text_add(&out->text, path.s, path.len);
    e->orig_path = git_text_add(&out->text, orig, orig_len);
    return true;
}

bool parse_unmerged(const char* rec, u32 len, GitStatusEntry* e, GitStatus* out) {
    // u XY sub m1 m2 m3 mW h1 h2 h3 path
    StTok f[10], path;
    if (!split_fields(rec, len, f, 10, &path) || !path.len) return false;
    if (!parse_xy(f[1], e) || !parse_sub(f[2], e)) return false;
    for (u32 i = 0; i < 3; ++i)
        if (!parse_octal(f[3 + i], &e->mode_stage[i]) || !is_hex(f[7 + i])) return false;
    if (!parse_octal(f[6], &e->mode_worktree)) return false;
    e->kind = GSK_UNMERGED;
    e->conflict = git_conflict_kind(e->x, e->y);
    for (u32 i = 0; i < 3; ++i) e->oid_stage[i] = git_text_add(&out->text, f[7 + i].s, f[7 + i].len);
    e->path = git_text_add(&out->text, path.s, path.len);
    return true;
}

} // namespace

bool git_status_parse(const char* data, u32 len, GitStatus* out, Err* err) {
    *out = {};
    git_text_add(&out->text, "", 0);
    u32 bad = 0, first_bad = 0;
    u32 i = 0;
    while (i < len) {
        const u32 b = i;
        while (i < len && data[i]) ++i;
        const char* rec = data + b;
        const u32 rlen = i - b;
        ++i;    // past the NUL (or the end)
        if (!rlen) continue;
        GitStatusEntry e = {};
        bool ok = true;
        switch (rec[0]) {
        case '#':
            parse_header(rec, rlen, out);
            continue;
        case '1':
            ok = rlen > 2 && rec[1] == ' ' && parse_ordinary(rec, rlen, &e, out);
            break;
        case '2': {
            // The original path is the next NUL-terminated field.
            const u32 ob = i < len ? i : len;
            u32 oe = ob;
            while (oe < len && data[oe]) ++oe;
            i = oe + 1;
            ok = rlen > 2 && rec[1] == ' ' && parse_rename(rec, rlen, data + ob, oe - ob, &e, out);
            break;
        }
        case 'u':
            ok = rlen > 2 && rec[1] == ' ' && parse_unmerged(rec, rlen, &e, out);
            break;
        case '?':
        case '!':
            ok = rlen > 2 && rec[1] == ' ';
            if (ok) {
                e.kind = rec[0] == '?' ? GSK_UNTRACKED : GSK_IGNORED;
                e.x = e.y = rec[0];
                e.index_state = e.worktree_state = git_file_state(rec[0]);
                e.path = git_text_add(&out->text, rec + 2, rlen - 2);
            }
            break;
        default:
            ok = false;
        }
        if (ok && e.path) {
            if (e.kind == GSK_UNMERGED) ++out->conflicted;
            if (!vec_push(&out->entries, e)) {
                err_set(err, "out of memory");
                return false;
            }
        } else {
            if (!bad) first_bad = b;
            ++bad;
        }
    }
    if (bad) {
        err_set(err, "git status: %u malformed record%s (first at byte %u)", bad, bad == 1 ? "" : "s", first_bad);
        return false;
    }
    return true;
}

bool git_status(const char* repo, const GitStatusOpts* opts, GitStatus* out, Err* err) {
    *out = {};
    const GitStatusOpts def;
    if (!opts) opts = &def;
    const char* args[8];
    u32 n = 0;
    args[n++] = "status";
    args[n++] = "--porcelain=v2";
    args[n++] = "--branch";
    args[n++] = "-z";
    args[n++] = opts->no_untracked ? "--untracked-files=no" : "--untracked-files=all";
    if (opts->ignore_submodule_dirty) args[n++] = "--ignore-submodules=dirty";
    if (opts->ignored_matching && !opts->no_untracked) args[n++] = "--ignored=matching";
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    g.cancel = opts->cancel;
    ProcResult r;
    if (!git_run(&g, &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = git_status_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}

void git_status_free(GitStatus* s) {
    vec_free(&s->entries);
    vec_free(&s->text);
    *s = {};
}

// ---- conflict markers ----

namespace {

// Line-start matcher for "<<<<<<<" followed by ' ', '\r', '\n' or the end. pos: -1 = rest of line skipped, 0..7 = '<'s seen.
struct MarkerScan {
    i32 pos;
    u32 count;
};

void marker_feed(MarkerScan* m, const char* p, u64 n) {
    for (u64 i = 0; i < n; ++i) {
        const char c = p[i];
        if (c == '\n') {
            if (m->pos == 7) ++m->count;
            m->pos = 0;
        } else if (m->pos < 0) {
            continue;
        } else if (m->pos < 7) {
            m->pos = c == '<' ? m->pos + 1 : -1;
        } else {
            if (c == ' ' || c == '\r') ++m->count;
            m->pos = -1;
        }
    }
}

bool safe_rel_path(const char* p) {
    if (!p[0] || p[0] == '/' || p[0] == '\\' || strchr(p, ':')) return false;
    const char* s = p;
    while (*s) {
        const char* e = s;
        while (*e && *e != '/' && *e != '\\') ++e;
        if (e - s == 2 && s[0] == '.' && s[1] == '.') return false;
        s = *e ? e + 1 : e;
    }
    return true;
}

} // namespace

u32 git_count_conflict_markers(const char* data, u64 len) {
    MarkerScan m = {};
    marker_feed(&m, data, len);
    return m.count + (m.pos == 7 ? 1 : 0);
}

bool git_conflict_markers(const char* repo, const char* path, u64 max_bytes, u32* count, Err* err) {
    *count = 0;
    if (!safe_rel_path(path)) {
        err_set(err, "invalid path '%s'", path);
        return false;
    }
    if (!max_bytes) max_bytes = 64 * MiB;
    const size_t rl = strlen(repo), pl = strlen(path);
    char* full = (char*)malloc(rl + pl + 2);
    wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (rl + pl + 2));
    if (!full || !w) {
        free(full);
        free(w);
        err_set(err, "out of memory");
        return false;
    }
    memcpy(full, repo, rl);
    full[rl] = '/';
    memcpy(full + rl + 1, path, pl + 1);
    HANDLE h = wide_from_utf8(w, (u32)(rl + pl + 2), full)
                   ? CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
                   : INVALID_HANDLE_VALUE;
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        err_set(err, "cannot open %s (error %lu)", full, GetLastError());
        free(full);
        return false;
    }
    free(full);
    const u32 chunk = 64 * 1024;
    char* buf = (char*)malloc(chunk);
    if (!buf) {
        CloseHandle(h);
        err_set(err, "out of memory");
        return false;
    }
    MarkerScan m = {};
    u64 total = 0;
    while (total < max_bytes) {
        const u32 want = max_bytes - total < chunk ? (u32)(max_bytes - total) : chunk;
        DWORD got = 0;
        if (!ReadFile(h, buf, want, &got, nullptr) || !got) break;
        marker_feed(&m, buf, got);
        total += got;
    }
    free(buf);
    CloseHandle(h);
    *count = m.count + (m.pos == 7 ? 1 : 0);
    return true;
}
