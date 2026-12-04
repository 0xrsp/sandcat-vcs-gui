#include "git/diff.h"
#include "core/file.h"
#include "core/text.h"
#include "git/git.h"
#include "git/repo.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

void diff_file_free(DiffFile* f) {
    vec_free(&f->hunks);
    vec_free(&f->lines);
    vec_free(&f->text);
    *f = {};
}

void diff_set_free(DiffSet* s) {
    for (u32 i = 0; i < s->files.count; ++i) diff_file_free(&s->files.data[i]);
    vec_free(&s->files);
    s->truncated = false;
}

// ---------------------------------------------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------------------------------------------

namespace {

struct Span {
    const char* p;
    u32 n;
};

bool span_starts(Span s, const char* prefix) {
    const u32 k = (u32)strlen(prefix);
    return s.n >= k && memcmp(s.p, prefix, k) == 0;
}

Span span_after(Span s, u32 k) { return k <= s.n ? Span{ s.p + k, s.n - k } : Span{ s.p + s.n, 0 }; }

// Cuts the next '\n'-terminated line (without the '\n') off [*p, end).
bool next_line(const char** p, const char* end, Span* line) {
    if (*p >= end) return false;
    const char* nl = (const char*)memchr(*p, '\n', (size_t)(end - *p));
    const char* e = nl ? nl : end;
    *line = { *p, (u32)(e - *p) };
    *p = nl ? nl + 1 : end;
    return true;
}

bool is_section_start(const char* p, const char* end) {
    const u64 left = (u64)(end - p);
    return (left >= 11 && memcmp(p, "diff --git ", 11) == 0) || (left >= 10 && memcmp(p, "diff --cc ", 10) == 0) ||
           (left >= 16 && memcmp(p, "diff --combined ", 16) == 0);
}

// Start of the next "diff --git" line after the line at p (end when none).
const char* next_section(const char* p, const char* end) {
    const char* nl = (const char*)memchr(p, '\n', (size_t)(end - p));
    while (nl) {
        const char* s = nl + 1;
        if (s >= end) break;
        if (is_section_start(s, end)) return s;
        nl = (const char*)memchr(s, '\n', (size_t)(end - s));
    }
    return end;
}

// A path token as git prints it: C-quoted ("a/\303\244 b.txt") or plain up to the end of the span. Plain tokens of
// ---/+++ lines end at a TAB (git appends one when the name contains a space). Returns the bytes consumed.
u32 read_path_token(Span s, bool cut_at_tab, Vec<char>* out) {
    out->count = 0;
    if (s.n && s.p[0] == '"') {
        u32 i = 1;
        while (i < s.n && s.p[i] != '"') {
            char c = s.p[i++];
            if (c == '\\' && i < s.n) {
                const char e = s.p[i++];
                switch (e) {
                case 'a': c = '\a'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'v': c = '\v'; break;
                default:
                    if (e >= '0' && e <= '7') {
                        u32 v = (u32)(e - '0');
                        for (u32 k = 0; k < 2 && i < s.n && s.p[i] >= '0' && s.p[i] <= '7'; ++k) v = v * 8 + (u32)(s.p[i++] - '0');
                        c = (char)(u8)v;
                    } else {
                        c = e;      // \\ and \" and anything unknown
                    }
                }
            }
            vec_push(out, c);
        }
        return i < s.n ? i + 1 : i;
    }
    u32 n = s.n;
    if (cut_at_tab) {
        const char* tab = (const char*)memchr(s.p, '\t', s.n);
        if (tab) n = (u32)(tab - s.p);
    }
    if (n && vec_reserve(out, n)) {
        memcpy(out->data, s.p, n);
        out->count = n;
    }
    return n;
}

void strip_prefix(Vec<char>* v, char which) {
    if (v->count >= 2 && v->data[0] == which && v->data[1] == '/') {
        memmove(v->data, v->data + 2, v->count - 2);
        v->count -= 2;
    }
}

bool is_dev_null(const Vec<char>* v) { return v->count == 9 && memcmp(v->data, "/dev/null", 9) == 0; }

bool parse_u32(Span* s, u32* out) {
    u64 v = 0;
    u32 i = 0;
    while (i < s->n && s->p[i] >= '0' && s->p[i] <= '9') {
        v = v * 10 + (u32)(s->p[i] - '0');
        if (v > 0xFFFFFFFFu) return false;
        ++i;
    }
    if (!i) return false;
    *out = (u32)v;
    *s = span_after(*s, i);
    return true;
}

u32 parse_octal(Span s) {
    u32 v = 0;
    for (u32 i = 0; i < s.n && i < 8 && s.p[i] >= '0' && s.p[i] <= '7'; ++i) v = v * 8 + (u32)(s.p[i] - '0');
    return v;
}

// "@@ -a[,b] +c[,d] @@ ..."
bool parse_hunk_header(Span line, DiffHunk* h) {
    if (!span_starts(line, "@@ -")) return false;
    Span s = span_after(line, 4);
    h->old_count = h->new_count = 1;
    if (!parse_u32(&s, &h->old_start)) return false;
    if (span_starts(s, ",")) {
        s = span_after(s, 1);
        if (!parse_u32(&s, &h->old_count)) return false;
    }
    if (!span_starts(s, " +")) return false;
    s = span_after(s, 2);
    if (!parse_u32(&s, &h->new_start)) return false;
    if (span_starts(s, ",")) {
        s = span_after(s, 1);
        if (!parse_u32(&s, &h->new_count)) return false;
    }
    return span_starts(s, " @@");
}

struct Parser {
    DiffFile* f;
    bool store;             // false once over a limit: lines are counted, not kept
    bool oom;
    u32 max_lines;
};

// text_add that records out-of-memory (and a table nearing 4 GiB) in the parser.
u32 ps_text(Parser* ps, const char* s, u32 n) {
    Vec<char>* t = &ps->f->text;
    if ((u64)t->count + n + 1 > 0xFFFFFFF0u) {
        ps->oom = true;
        return 0;
    }
    const u32 off = text_add(t, s, n);
    if (!t->count || (n && !off)) ps->oom = true;
    return off;
}

bool add_line(Parser* ps, u8 kind, u32 old_no, u32 new_no, Span text) {
    DiffFile* f = ps->f;
    if (kind == DL_ADD) ++f->added;
    if (kind == DL_DEL) ++f->removed;
    if (!ps->store) return true;
    if (ps->max_lines && f->lines.count >= ps->max_lines) {
        ps->store = false;
        f->too_large = true;
        return true;
    }
    DiffLine* l = vec_push(&f->lines);
    if (!l) {
        ps->oom = true;
        return false;
    }
    l->kind = kind;
    l->old_no = old_no;
    l->new_no = new_no;
    l->text = ps_text(ps, text.p, text.n);
    l->len = text.n;
    if (f->hunks.count) ++f->hunks.data[f->hunks.count - 1].line_count;
    return !ps->oom;
}

void set_err(Err* err, const char* what, u32 line_no) { err_set(err, "malformed diff output (line %u): %s", line_no, what); }

// Parses one file section [p, end).
bool parse_section(const char* p, const char* end, const DiffOpts* o, DiffFile* f, Err* err) {
    Parser ps = {};
    ps.f = f;
    ps.store = true;
    ps.max_lines = o ? o->max_lines : 0;
    if (o && o->max_bytes && (u64)(end - p) > o->max_bytes) {
        ps.store = false;
        f->too_large = true;
    }
    if ((u64)(end - p) > 0xF0000000ull) {
        ps.store = false;
        f->too_large = true;
    }
    if (ps.store) vec_reserve(&f->text, (u32)(end - p) + 64);
    ps_text(&ps, "", 0);

    Vec<char> hdr_a = {}, hdr_b = {}, minus = {}, plus = {}, from = {}, to = {};
    bool have_hdr = false, have_minus = false, have_plus = false, have_from = false, have_to = false;
    bool minus_null = false, plus_null = false, in_hunk = false, ok = true;
    u32 old_left = 0, new_left = 0, old_no = 0, new_no = 0, line_no = 0;
    u8 last_body = 0xFF;    // kind of the previous hunk body line (for "\ No newline")
    Span line;

    while (ok && next_line(&p, end, &line)) {
        ++line_no;
        if (in_hunk && (old_left || new_left)) {
            const char c = line.n ? line.p[0] : ' ';     // an empty line is empty context (diff.suppressBlankEmpty)
            const Span text = span_after(line, line.n ? 1 : 0);
            if (c == ' ' && old_left && new_left) {
                ok = add_line(&ps, DL_CONTEXT, old_no++, new_no++, text);
                --old_left, --new_left;
                last_body = DL_CONTEXT;
            } else if (c == '-' && old_left) {
                ok = add_line(&ps, DL_DEL, old_no++, 0, text);
                --old_left;
                last_body = DL_DEL;
            } else if (c == '+' && new_left) {
                ok = add_line(&ps, DL_ADD, 0, new_no++, text);
                --new_left;
                last_body = DL_ADD;
            } else if (c == '\\' && last_body != 0xFF) {
                ok = add_line(&ps, DL_NO_NEWLINE, 0, 0, line);
                last_body = 0xFF;
            } else {
                set_err(err, "unexpected line inside a hunk", line_no);
                ok = false;
                break;
            }
            if (!ok) set_err(err, "out of memory", line_no);
            continue;
        }
        if (span_starts(line, "@@@")) {
            set_err(err, "combined diffs are not supported", line_no);
            ok = false;
            break;
        }
        if (span_starts(line, "@@ ")) {
            DiffHunk h = {};
            if (!parse_hunk_header(line, &h)) {
                set_err(err, "bad hunk header", line_no);
                ok = false;
                break;
            }
            in_hunk = true;
            old_left = h.old_count, new_left = h.new_count;
            old_no = h.old_start, new_no = h.new_start;
            last_body = 0xFF;
            if (ps.store) {
                if (ps.max_lines && f->lines.count >= ps.max_lines) {
                    ps.store = false;
                    f->too_large = true;
                } else {
                    h.first_line = f->lines.count;
                    if (!vec_push(&f->hunks, h)) ps.oom = true;
                }
            }
            if (!add_line(&ps, DL_HUNK, 0, 0, line)) {
                set_err(err, "out of memory", line_no);
                ok = false;
            }
            continue;
        }
        if (in_hunk) {
            if (line.n && line.p[0] == '\\' && last_body != 0xFF) {
                ok = add_line(&ps, DL_NO_NEWLINE, 0, 0, line);
                last_body = 0xFF;
            }
            continue;       // anything else after the last hunk is ignored
        }
        // Extended header lines.
        if (span_starts(line, "diff --git ")) {
            if (have_hdr) break;        // a second file: the caller splits sections, stop here
            have_hdr = true;
            const Span s = span_after(line, 11);
            if (s.n && s.p[0] == '"') {
                const u32 used = read_path_token(s, false, &hdr_a);
                Span rest = span_after(s, used);
                if (span_starts(rest, " ")) rest = span_after(rest, 1);
                read_path_token(rest, false, &hdr_b);
            } else if (s.n && s.p[s.n - 1] == '"') {
                // plain a, quoted b: find ` "b/`
                u32 k = 0;
                for (u32 i = 0; i + 4 <= s.n; ++i)
                    if (memcmp(s.p + i, " \"b/", 4) == 0) k = i;
                read_path_token({ s.p, k }, false, &hdr_a);
                read_path_token(span_after(s, k + 1), false, &hdr_b);
            } else {
                // "a/X b/X": the same name twice when not renamed; otherwise split at the first " b/".
                u32 k = 0;
                if (s.n >= 5 && (s.n - 1) % 2 == 0) {
                    const u32 half = (s.n - 1) / 2;
                    if (s.p[half] == ' ' && half >= 2 && memcmp(s.p + 2, s.p + half + 3, half - 2) == 0) k = half;
                }
                if (!k)
                    for (u32 i = 0; i + 3 <= s.n; ++i)
                        if (memcmp(s.p + i, " b/", 3) == 0) {
                            k = i;
                            break;
                        }
                if (k) {
                    read_path_token({ s.p, k }, false, &hdr_a);
                    read_path_token(span_after(s, k + 1), false, &hdr_b);
                }
            }
            strip_prefix(&hdr_a, 'a');
            strip_prefix(&hdr_b, 'b');
        } else if (span_starts(line, "old mode ")) {
            f->old_mode = parse_octal(span_after(line, 9));
        } else if (span_starts(line, "new mode ")) {
            f->new_mode = parse_octal(span_after(line, 9));
        } else if (span_starts(line, "deleted file mode ")) {
            f->status = DFS_DELETED;
            f->old_mode = parse_octal(span_after(line, 18));
        } else if (span_starts(line, "new file mode ")) {
            f->status = DFS_ADDED;
            f->new_mode = parse_octal(span_after(line, 14));
        } else if (span_starts(line, "rename from ") || span_starts(line, "copy from ")) {
            const bool ren = line.p[0] == 'r';
            f->status = ren ? DFS_RENAMED : DFS_COPIED;
            read_path_token(span_after(line, ren ? 12 : 10), false, &from);
            have_from = true;
        } else if (span_starts(line, "rename to ") || span_starts(line, "copy to ")) {
            const bool ren = line.p[0] == 'r';
            f->status = ren ? DFS_RENAMED : DFS_COPIED;
            read_path_token(span_after(line, ren ? 10 : 8), false, &to);
            have_to = true;
        } else if (span_starts(line, "index ")) {
            // "index abc..def 100644"
            const Span s = span_after(line, 6);
            const char* sp = (const char*)memchr(s.p, ' ', s.n);
            if (sp) {
                const u32 mode = parse_octal(span_after(s, (u32)(sp - s.p) + 1));
                if (!f->old_mode && f->status != DFS_ADDED) f->old_mode = mode;
                if (!f->new_mode && f->status != DFS_DELETED) f->new_mode = mode;
            }
        } else if (span_starts(line, "--- ")) {
            read_path_token(span_after(line, 4), true, &minus);
            minus_null = is_dev_null(&minus);
            strip_prefix(&minus, 'a');
            have_minus = true;
        } else if (span_starts(line, "+++ ")) {
            read_path_token(span_after(line, 4), true, &plus);
            plus_null = is_dev_null(&plus);
            strip_prefix(&plus, 'b');
            have_plus = true;
        } else if (span_starts(line, "Binary files ")) {
            f->binary = true;
        } else if (span_starts(line, "GIT binary patch")) {
            f->binary = true;
            break;
        }
        // similarity / dissimilarity index and unknown header lines: ignored
    }
    if (ok && in_hunk && (old_left || new_left)) {
        set_err(err, "the diff ends inside a hunk", line_no);
        ok = false;
    }
    if (ps.oom && ok) {
        set_err(err, "out of memory", line_no);
        ok = false;
    }

    if (minus_null && f->status == DFS_MODIFIED) f->status = DFS_ADDED;
    if (plus_null && f->status == DFS_MODIFIED) f->status = DFS_DELETED;
    const Vec<char>* np = have_to ? &to : (have_plus && !plus_null) ? &plus : (have_minus && !minus_null && plus_null) ? &minus : &hdr_b;
    const Vec<char>* op = have_from ? &from : (have_minus && !minus_null) ? &minus : (have_plus && !plus_null && minus_null) ? &plus : &hdr_a;
    if (!np->count) np = op;
    if (!op->count) op = np;
    f->path = ps_text(&ps, np->data, np->count);
    f->old_path = (op->count == np->count && (!op->count || memcmp(op->data, np->data, op->count) == 0))
                      ? f->path
                      : ps_text(&ps, op->data, op->count);
    if (f->status == DFS_MODIFIED && f->old_mode && f->new_mode && (f->old_mode & 0170000) != (f->new_mode & 0170000))
        f->status = DFS_TYPECHANGE;
    if (f->old_mode == 0160000 || f->new_mode == 0160000) f->submodule = true;
    if (f->too_large) {
        vec_free(&f->lines);
        vec_free(&f->hunks);
    }
    vec_free(&hdr_a), vec_free(&hdr_b), vec_free(&minus), vec_free(&plus), vec_free(&from), vec_free(&to);
    return ok;
}

}  // namespace

bool diff_parse(const char* data, u64 size, const DiffOpts* opts, DiffFile* out, Err* err) {
    *out = {};
    const char* p = data;
    const char* end = data + size;
    if (!data || !size) {
        vec_push(&out->text, '\0');
        return true;
    }
    // Skip anything before the first section (e.g. `git show` headers) when there is one.
    const char* first = is_section_start(p, end) ? p : next_section(p, end);
    if (first < end) p = first;
    const char* stop = next_section(p, end);
    return parse_section(p, stop, opts, out, err);
}

bool diff_parse_all(const char* data, u64 size, const DiffOpts* opts, DiffSet* out, Err* err) {
    *out = {};
    if (!data || !size) return true;
    const char* end = data + size;
    const char* p = is_section_start(data, end) ? data : next_section(data, end);
    bool ok = true;
    Err tmp;
    while (p < end) {
        const char* stop = next_section(p, end);
        DiffFile* f = vec_push(&out->files);
        if (!f) {
            err_set(err, "out of memory");
            return false;
        }
        if (!parse_section(p, stop, opts, f, ok ? err : &tmp)) ok = false;
        p = stop;
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// Runners
// ---------------------------------------------------------------------------------------------------------------

bool diff_rev_ok(const char* rev) {
    if (!rev || !rev[0] || rev[0] == '-') return false;
    for (const char* p = rev; *p; ++p)
        if ((u8)*p < 0x20 || *p == 0x7f) return false;
    return true;
}

bool diff_empty_tree(const char* repo, char* out, u32 cap, Err* err) {
    if (cap) out[0] = 0;
    u8 format;
    if (!git_object_format(repo, &format, err)) return false;
    const char* id = git_empty_tree_id(format);
    if (strlen(id) >= cap) {
        err_set(err, "buffer too small for the empty tree id");
        return false;
    }
    memcpy(out, id, strlen(id) + 1);
    return true;
}

namespace {

struct DiffArgs {
    const char* a[40];
    u32 n;
    char ctx[24];
};

void push_arg(DiffArgs* d, const char* s) {
    if (d->n < ARRAY_COUNT(d->a)) d->a[d->n++] = s;
}

void diff_args_begin(DiffArgs* d, const DiffOpts* o, bool no_index) {
    d->n = 0;
    push_arg(d, "diff");
    if (no_index) push_arg(d, "--no-index");
    static const char* fixed[] = { "--no-ext-diff", "--no-textconv", "--no-color", "--patch", "--src-prefix=a/",
                                   "--dst-prefix=b/", "--no-relative", "--submodule=short" };
    for (const char* f : fixed) push_arg(d, f);
    if (o && o->ignore_whitespace) push_arg(d, "-w");
    if (o && o->context >= 0) {
        snprintf(d->ctx, sizeof(d->ctx), "-U%d", o->context);
        push_arg(d, d->ctx);
    }
    push_arg(d, o && o->no_renames ? "--no-renames" : "-M");
}

}  // namespace

bool diff_path_ok(const char* path) {
    if (!path || !path[0] || path[0] == '/' || path[0] == '\\' || strchr(path, ':')) return false;
    // no ".." component
    const char* p = path;
    while (*p) {
        const char* e = p;
        while (*e && *e != '/' && *e != '\\') ++e;
        if (e - p == 2 && p[0] == '.' && p[1] == '.') return false;
        p = *e ? e + 1 : e;
    }
    return true;
}

bool diff_head_unborn(const char* repo) {
    char sha[80];
    bool unborn = false;
    return git_head_commit(repo, sha, sizeof(sha), &unborn, nullptr) && unborn;
}

namespace {

// Runs git, accepting exit codes <= max_ok_code; stdout in r. max_stdout (0 = none): over it git is stopped and the
// call succeeds with r->out_limited set (the caller reports too_large).
bool run_diff(const char* repo, const DiffArgs* d, u32 max_ok_code, u64 max_stdout, ProcResult* r, Err* err) {
    static const char* env[] = { "GIT_LITERAL_PATHSPECS=1" };
    GitRun g = {};
    g.cwd = repo;
    g.args = d->a;
    g.arg_count = d->n;
    g.env = env;
    g.env_count = 1;
    g.max_stdout = max_stdout;
    git_run(&g, r);
    if (r->out_limited) return true;
    if (!r->started || r->cancelled || r->timed_out || r->exit_code > max_ok_code) {
        git_err(err, r);
        return false;
    }
    return true;
}

// Moves the file named `path` (or the only / first one) out of the set into out.
void pick_file(DiffSet* set, const char* path, DiffFile* out) {
    u32 pick = 0;
    for (u32 i = 0; i < set->files.count; ++i)
        if (path && !strcmp(diff_str(&set->files.data[i], set->files.data[i].path), path)) {
            pick = i;
            break;
        }
    if (pick < set->files.count) {
        *out = set->files.data[pick];
        set->files.data[pick] = {};
    }
}

// Re-points f->path (and old_path) at the given names when the output had none (no changes).
void ensure_paths(DiffFile* f, const char* path, const char* old_path) {
    text_add(&f->text, "", 0);
    if (f->path && f->path < f->text.count && f->text.data[f->path]) return;
    f->path = text_add_str(&f->text, path);
    f->old_path = old_path && old_path[0] && strcmp(old_path, path) ? text_add_str(&f->text, old_path) : f->path;
}

// Parses the output, picks `path`. An empty output is "no changes".
bool finish(const ProcResult* r, const char* path, const char* old_path, const DiffOpts* o, DiffFile* out, Err* err) {
    DiffSet set;
    const bool ok = diff_parse_all(r->out.data, r->out.count, o, &set, err);
    pick_file(&set, path, out);
    diff_set_free(&set);
    ensure_paths(out, path, old_path);
    return ok;
}

// repo\path as UTF-16 with backslashes; false when it doesn't fit (never a cut path: that could name another file).
bool worktree_path_w(const char* repo, const char* path, wchar_t* out, u32 cap) {
    char full[4096];
    const int n = snprintf(full, sizeof(full), "%s\\%s", repo, path);
    if (n <= 0 || (u32)n >= sizeof(full) || !wide_from_utf8(out, cap, full)) return false;
    for (wchar_t* c = out; *c; ++c)
        if (*c == L'/') *c = L'\\';
    return true;
}

bool file_size(const char* repo, const char* path, u64* size) {
    wchar_t w[4096];
    if (!worktree_path_w(repo, path, w, ARRAY_COUNT(w))) return false;
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(w, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    *size = ((u64)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return true;
}

// An over-the-limit working-tree file: skip running git at all.
bool too_large_upfront(const char* repo, const char* path, const char* old_path, const DiffOpts* o, u8 status,
                       DiffFile* out) {
    u64 size = 0;
    if (!o || !o->max_bytes || !file_size(repo, path, &size) || size <= o->max_bytes) return false;
    *out = {};
    out->status = status;
    out->too_large = true;
    ensure_paths(out, path, old_path);
    if (old_path && old_path[0] && strcmp(old_path, path)) out->status = DFS_RENAMED;
    return true;
}

// First parent of `rev` into parent ("" for a root commit).
bool first_parent(const char* repo, const char* rev, char* parent, u32 cap, Err* err) {
    const char* args[] = { "rev-list", "--parents", "-n", "1", rev, "--" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    parent[0] = 0;
    const char* sp = r.out.data ? strchr(r.out.data, ' ') : nullptr;
    const char* nl = r.out.data ? strchr(r.out.data, '\n') : nullptr;
    if (sp && (!nl || sp < nl)) {
        u32 n = 0;
        for (const char* p = sp + 1; *p && *p != ' ' && *p != '\n' && n + 1 < cap; ++p) parent[n++] = *p;
        parent[n] = 0;
    }
    proc_result_free(&r);
    return true;
}

bool diff_two(const char* repo, const char* a, const char* b, const char* path, const char* old_path,
              const DiffOpts* o, DiffFile* out, Err* err) {
    const bool two_paths = old_path && old_path[0] && strcmp(old_path, path);
    DiffArgs d;
    diff_args_begin(&d, o, false);
    push_arg(&d, a);
    if (b) push_arg(&d, b);
    push_arg(&d, "--");
    if (two_paths) push_arg(&d, old_path);
    push_arg(&d, path);
    // max_bytes is per file section: one path gives one section, a rename without -M two. Output over that many
    // limits has a section over the limit, so git is stopped there instead of buffering the rest.
    u64 limit = DIFF_SET_MAX_BYTES;     // "no limit" still has one: a hostile file can't fill our memory
    if (o && o->max_bytes && o->max_bytes < (1ull << 60)) limit = o->max_bytes * (two_paths ? 2 : 1);
    ProcResult r;
    if (!run_diff(repo, &d, 0, limit, &r, err)) {
        proc_result_free(&r);
        return false;
    }
    if (r.out_limited) {
        proc_result_free(&r);
        *out = {};
        out->status = two_paths ? DFS_RENAMED : DFS_MODIFIED;      // not known without the output
        out->too_large = true;
        ensure_paths(out, path, old_path);
        return true;
    }
    const bool ok = finish(&r, path, old_path, o, out, err);
    proc_result_free(&r);
    return ok;
}

}  // namespace

bool git_diff_worktree(const char* repo, const char* path, const char* old_path, const DiffOpts* o, DiffFile* out,
                       Err* err) {
    *out = {};
    if (!diff_path_ok(path) || (old_path && old_path[0] && !diff_path_ok(old_path))) {
        err_set(err, "invalid path");
        return false;
    }
    if (too_large_upfront(repo, path, old_path, o, DFS_MODIFIED, out)) return true;
    Err first;
    if (diff_two(repo, "HEAD", nullptr, path, old_path, o, out, &first)) return true;
    diff_file_free(out);
    if (!diff_head_unborn(repo)) {
        if (err) *err = first;
        return false;
    }
    char empty[72];
    if (!diff_empty_tree(repo, empty, sizeof(empty), err)) return false;
    return diff_two(repo, empty, nullptr, path, old_path, o, out, err);
}

bool git_diff_untracked(const char* repo, const char* path, const DiffOpts* o, DiffFile* out, Err* err) {
    *out = {};
    if (!diff_path_ok(path)) {
        err_set(err, "invalid path");
        return false;
    }
    if (too_large_upfront(repo, path, nullptr, o, DFS_UNTRACKED, out)) return true;
    DiffArgs d;
    diff_args_begin(&d, o, true);
    push_arg(&d, "--");
    push_arg(&d, "NUL");
    push_arg(&d, path);
    ProcResult r;
    // Exit 1 = differences, but also "error: Could not access 'x'" (then without output).
    const u64 limit = o && o->max_bytes ? o->max_bytes : DIFF_SET_MAX_BYTES;
    if (!run_diff(repo, &d, 1, limit, &r, err)) {
        proc_result_free(&r);
        return false;
    }
    if (r.out_limited) {        // grew past the limit after the size check
        proc_result_free(&r);
        out->status = DFS_UNTRACKED;
        out->too_large = true;
        ensure_paths(out, path, nullptr);
        return true;
    }
    if (r.exit_code == 1 && !r.out.count) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = diff_parse(r.out.data, r.out.count, o, out, err);
    proc_result_free(&r);
    // --no-index names the file as given; make sure the result carries the repository-relative path.
    out->path = 0;
    ensure_paths(out, path, nullptr);
    out->status = DFS_UNTRACKED;
    return ok;
}

bool git_diff_commit(const char* repo, const char* sha, const char* path, const char* old_path, const DiffOpts* o,
                     DiffFile* out, Err* err) {
    *out = {};
    if (!diff_rev_ok(sha) || !diff_path_ok(path) || (old_path && old_path[0] && !diff_path_ok(old_path))) {
        err_set(err, "invalid revision or path");
        return false;
    }
    char parent[72];
    if (!first_parent(repo, sha, parent, sizeof(parent), err)) return false;
    if (!parent[0] && !diff_empty_tree(repo, parent, sizeof(parent), err)) return false;
    return diff_two(repo, parent, sha, path, old_path, o, out, err);
}

bool git_diff_revs(const char* repo, const char* rev_a, const char* rev_b, const char* path, const char* old_path,
                   const DiffOpts* o, DiffFile* out, Err* err) {
    *out = {};
    if ((rev_a && !diff_rev_ok(rev_a)) || !diff_rev_ok(rev_b) || !diff_path_ok(path) ||
        (old_path && old_path[0] && !diff_path_ok(old_path))) {
        err_set(err, "invalid revision or path");
        return false;
    }
    char empty[72];
    if (!rev_a) {
        if (!diff_empty_tree(repo, empty, sizeof(empty), err)) return false;
        rev_a = empty;
    }
    return diff_two(repo, rev_a, rev_b, path, old_path, o, out, err);
}

bool git_diff_revs_all(const char* repo, const char* rev_a, const char* rev_b, const DiffOpts* o, DiffSet* out,
                       Err* err) {
    *out = {};
    char a[72], b[72];
    if (!rev_b) {
        // a commit vs its first parent
        if (!diff_rev_ok(rev_a)) {
            err_set(err, "invalid revision");
            return false;
        }
        if (!first_parent(repo, rev_a, a, sizeof(a), err)) return false;
        if (!a[0] && !diff_empty_tree(repo, a, sizeof(a), err)) return false;
        snprintf(b, sizeof(b), "%s", rev_a);
        if (strlen(rev_a) >= sizeof(b)) {
            err_set(err, "invalid revision");
            return false;
        }
        rev_a = a;
        rev_b = b;
    } else if (!rev_a) {
        if (!diff_empty_tree(repo, a, sizeof(a), err)) return false;
        rev_a = a;
    }
    if (!diff_rev_ok(rev_a) || !diff_rev_ok(rev_b)) {
        err_set(err, "invalid revision");
        return false;
    }
    DiffArgs d;
    diff_args_begin(&d, o, false);
    push_arg(&d, rev_a);
    push_arg(&d, rev_b);
    push_arg(&d, "--");
    ProcResult r;
    if (!run_diff(repo, &d, 0, o && o->max_total_bytes ? o->max_total_bytes : DIFF_SET_MAX_BYTES, &r, err)) {
        proc_result_free(&r);
        return false;
    }
    if (!r.out_limited) {
        const bool ok = diff_parse_all(r.out.data, r.out.count, o, out, err);
        proc_result_free(&r);
        return ok;
    }
    // Cut at the limit: the last section is incomplete (its parse error doesn't count); drop it.
    Err cut;
    diff_parse_all(r.out.data, r.out.count, o, out, &cut);
    proc_result_free(&r);
    if (out->files.count) diff_file_free(&out->files.data[--out->files.count]);
    out->truncated = true;
    return true;
}

bool git_blob_bytes(const char* repo, const char* rev, const char* path, u64 max_bytes, Vec<u8>* out, Err* err) {
    *out = {};
    if (!diff_rev_ok(rev) || !diff_path_ok(path)) {
        err_set(err, "invalid revision or path");
        return false;
    }
    Vec<char> spec = {};
    const u32 rl = (u32)strlen(rev), pl = (u32)strlen(path);
    if (!vec_reserve(&spec, rl + pl + 2)) {
        err_set(err, "out of memory");
        return false;
    }
    memcpy(spec.data, rev, rl);
    spec.data[rl] = ':';
    memcpy(spec.data + rl + 1, path, pl + 1);
    ProcResult r;
    if (max_bytes) {
        const char* sargs[] = { "cat-file", "-s", spec.data };
        if (!git_simple(repo, sargs, ARRAY_COUNT(sargs), &r)) {
            git_err(err, &r);
            proc_result_free(&r);
            vec_free(&spec);
            return false;
        }
        const u64 size = strtoull(r.out.data, nullptr, 10);
        proc_result_free(&r);
        if (size > max_bytes) {
            err_set(err, "%s is too large (%llu bytes)", path, (unsigned long long)size);
            vec_free(&spec);
            return false;
        }
    }
    // Bounded by the caller's max as well (the blob behind rev:path may change between the two calls).
    const char* args[] = { "cat-file", "blob", spec.data };
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = ARRAY_COUNT(args);
    g.max_stdout = max_bytes ? max_bytes : DIFF_BLOB_MAX_BYTES;
    const bool ok = git_run(&g, &r);
    vec_free(&spec);
    if (r.out_limited) {
        err_set(err, "%s is too large (over %llu bytes)", path, (unsigned long long)g.max_stdout);
        proc_result_free(&r);
        return false;
    }
    if (!ok) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    // Hand the stdout buffer over as bytes.
    out->data = (u8*)r.out.data;
    out->count = r.out.count;
    out->cap = r.out.cap;
    r.out = {};
    proc_result_free(&r);
    return true;
}

bool git_worktree_bytes(const char* repo, const char* path, u64 max_bytes, Vec<u8>* out, Err* err) {
    *out = {};
    if (!diff_path_ok(path)) {
        err_set(err, "invalid path");
        return false;
    }
    wchar_t w[4096];
    if (!worktree_path_w(repo, path, w, ARRAY_COUNT(w))) {
        err_set(err, "path too long");
        return false;
    }
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err_set(err, "cannot open %s (error %lu)", path, GetLastError());
        return false;
    }
    LARGE_INTEGER sz;
    bool ok = GetFileSizeEx(h, &sz) != 0;
    if (ok && ((max_bytes && (u64)sz.QuadPart > max_bytes) || (u64)sz.QuadPart > 0xF0000000ull)) {
        err_set(err, "%s is too large (%llu bytes)", path, (unsigned long long)sz.QuadPart);
        CloseHandle(h);
        return false;
    }
    const u32 size = ok ? (u32)sz.QuadPart : 0;
    if (ok && !vec_reserve(out, size + 1)) ok = false;
    u32 got = 0;
    while (ok && got < size) {
        DWORD n = 0;
        if (!ReadFile(h, out->data + got, size - got, &n, nullptr) || !n) break;
        got += n;
    }
    CloseHandle(h);
    if (!ok) {
        vec_free(out);
        err_set(err, "cannot read %s", path);
        return false;
    }
    out->count = got;
    return true;
}
