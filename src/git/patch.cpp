#include "git/patch.h"
#include "core/text.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------------------------------------------

static bool selectable(const DiffFile* f, u32 line) {
    return line < f->lines.count && (f->lines.data[line].kind == DL_ADD || f->lines.data[line].kind == DL_DEL);
}

bool diff_sel_init(DiffSelection* s, const DiffFile* f, bool all) {
    const u32 words = (f->lines.count + 63) / 64;
    s->bits.count = 0;
    if (!vec_reserve(&s->bits, words ? words : 1)) {
        s->line_count = 0;
        return false;
    }
    memset(s->bits.data, 0, sizeof(u64) * (words ? words : 1));
    s->bits.count = words;
    s->line_count = f->lines.count;
    if (all) diff_sel_set_all(s, f, true);
    return true;
}

void diff_sel_free(DiffSelection* s) {
    vec_free(&s->bits);
    s->line_count = 0;
}

bool diff_sel_get(const DiffSelection* s, u32 line) {
    if (line >= s->line_count || line / 64 >= s->bits.count) return false;
    return (s->bits.data[line / 64] >> (line % 64)) & 1;
}

void diff_sel_set(DiffSelection* s, const DiffFile* f, u32 line, bool on) {
    if (line >= s->line_count || line / 64 >= s->bits.count || !selectable(f, line)) return;
    const u64 bit = 1ull << (line % 64);
    if (on) s->bits.data[line / 64] |= bit;
    else s->bits.data[line / 64] &= ~bit;
}

void diff_sel_set_all(DiffSelection* s, const DiffFile* f, bool on) {
    for (u32 i = 0; i < s->line_count && i < f->lines.count; ++i) diff_sel_set(s, f, i, on);
}

void diff_sel_toggle_line(DiffSelection* s, const DiffFile* f, u32 line) { diff_sel_set(s, f, line, !diff_sel_get(s, line)); }

void diff_sel_set_range(DiffSelection* s, const DiffFile* f, u32 first, u32 last, bool on) {
    if (first > last) {
        const u32 t = first;
        first = last;
        last = t;
    }
    for (u32 i = first; i <= last && i < s->line_count; ++i) diff_sel_set(s, f, i, on);
}

static void hunk_range(const DiffFile* f, u32 hunk, u32* b, u32* e) {
    *b = *e = 0;
    if (hunk >= f->hunks.count) return;
    const DiffHunk* h = &f->hunks.data[hunk];
    *b = h->first_line < f->lines.count ? h->first_line : f->lines.count;
    const u64 end = (u64)h->first_line + h->line_count;
    *e = end < f->lines.count ? (u32)end : f->lines.count;
}

void diff_sel_toggle_hunk(DiffSelection* s, const DiffFile* f, u32 hunk) {
    const bool on = diff_sel_hunk_state(s, f, hunk) != DSS_ALL;
    u32 b, e;
    hunk_range(f, hunk, &b, &e);
    for (u32 i = b; i < e; ++i) diff_sel_set(s, f, i, on);
}

u32 diff_sel_count(const DiffSelection* s, const DiffFile* f) {
    u32 n = 0;
    for (u32 i = 0; i < f->lines.count; ++i) n += selectable(f, i) && diff_sel_get(s, i);
    return n;
}

u32 diff_sel_selectable(const DiffFile* f) {
    u32 n = 0;
    for (u32 i = 0; i < f->lines.count; ++i) n += selectable(f, i);
    return n;
}

DiffSelState diff_sel_state(const DiffSelection* s, const DiffFile* f) {
    const u32 all = diff_sel_selectable(f);
    if (!all) return DSS_ALL;
    const u32 n = diff_sel_count(s, f);
    return n == 0 ? DSS_NONE : n == all ? DSS_ALL : DSS_PARTIAL;
}

DiffSelState diff_sel_hunk_state(const DiffSelection* s, const DiffFile* f, u32 hunk) {
    u32 b, e, all = 0, n = 0;
    hunk_range(f, hunk, &b, &e);
    for (u32 i = b; i < e; ++i)
        if (selectable(f, i)) {
            ++all;
            n += diff_sel_get(s, i);
        }
    return n == 0 ? DSS_NONE : n == all ? DSS_ALL : DSS_PARTIAL;
}

// ---------------------------------------------------------------------------------------------------------------
// Patch text
// ---------------------------------------------------------------------------------------------------------------

namespace {

PRINTF_FMT(2, 3) void putf(Vec<char>* o, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) text_append(o, buf, (u32)n < sizeof(buf) ? (u32)n : (u32)sizeof(buf) - 1);
}

enum PatchMode { PM_STAGE, PM_DISCARD };

// One output line of a hunk: which images (pre = the patch's old side, post = its new side) it belongs to.
struct PatchOp {
    u32 line;               // DiffFile.lines index (text source)
    bool pre, post;
    bool noeol;             // the source line is followed by "\ No newline at end of file"
};

bool line_noeol(const DiffFile* f, u32 i, u32 hunk_end) {
    return i + 1 < hunk_end && f->lines.data[i + 1].kind == DL_NO_NEWLINE;
}

void put_line(Vec<char>* o, char prefix, const DiffFile* f, u32 line, bool noeol) {
    const DiffLine* l = &f->lines.data[line];
    text_append(o, &prefix, 1);
    if (l->text < f->text.count && l->len <= f->text.count - l->text) text_append(o, f->text.data + l->text, l->len);
    text_append_str(o, "\n");
    if (noeol) text_append_str(o, "\\ No newline at end of file\n");
}

u32 mode_or_default(u32 m) { return m ? m : 0100644; }

}  // namespace

void patch_put_path(Vec<char>* out, const char* prefix, const char* path) {
    bool quote = false;
    for (const u8* p = (const u8*)path; *p; ++p)
        if (*p < 0x20 || *p == '"' || *p == '\\' || *p == 0x7f || *p == ' ') quote = true;
    if (!quote) {
        text_append_str(out, prefix);
        text_append_str(out, path);
        return;
    }
    text_append_str(out, "\"");
    text_append_str(out, prefix);
    for (const u8* p = (const u8*)path; *p; ++p) {
        const u8 c = *p;
        switch (c) {
        case '"': text_append_str(out, "\\\""); break;
        case '\\': text_append_str(out, "\\\\"); break;
        case '\t': text_append_str(out, "\\t"); break;
        case '\n': text_append_str(out, "\\n"); break;
        case '\r': text_append_str(out, "\\r"); break;
        default:
            if (c < 0x20 || c >= 0x7f) putf(out, "\\%03o", c);
            else text_append(out, (const char*)p, 1);
        }
    }
    text_append_str(out, "\"");
}

static bool build(const DiffFile* f, const DiffSelection* s, PatchMode mode, Vec<char>* out, Err* err) {
    out->count = 0;
    if (out->data) out->data[0] = 0;
    if (f->binary || f->too_large || f->submodule) {
        err_set(err, "line selection is not possible for a %s file", f->binary ? "binary" : f->too_large ? "too large" : "submodule");
        return false;
    }
    if (s->line_count != f->lines.count) {
        err_set(err, "the line selection does not match the diff");
        return false;
    }
    if (!diff_sel_count(s, f)) return true;

    const char* path = diff_str(f, f->path);
    const char* old_path = diff_str(f, f->old_path);
    const bool is_new = f->status == DFS_ADDED || f->status == DFS_UNTRACKED;
    const bool is_del = f->status == DFS_DELETED;
    const bool all = diff_sel_count(s, f) == diff_sel_selectable(f);

    // Header.
    Vec<char> o = {};
    if (mode == PM_STAGE) {
        const bool renamed = (f->status == DFS_RENAMED || f->status == DFS_COPIED) && strcmp(path, old_path);
        const char* a = renamed ? old_path : path;
        text_append_str(&o, "diff --git ");
        patch_put_path(&o, "a/", a);
        text_append_str(&o, " ");
        patch_put_path(&o, "b/", path);
        text_append_str(&o, "\n");
        if (is_new) {
            putf(&o, "new file mode %o\n--- /dev/null\n+++ ", mode_or_default(f->new_mode));
            patch_put_path(&o, "b/", path);
            text_append_str(&o, "\n");
        } else if (is_del && all) {
            putf(&o, "deleted file mode %o\n--- ", mode_or_default(f->old_mode));
            patch_put_path(&o, "a/", path);
            text_append_str(&o, "\n+++ /dev/null\n");
        } else {
            if (f->old_mode && f->new_mode && f->old_mode != f->new_mode && !is_del)
                putf(&o, "old mode %o\nnew mode %o\n", f->old_mode, f->new_mode);
            if (renamed) {
                const bool copy = f->status == DFS_COPIED;
                text_append_str(&o, copy ? "copy from " : "rename from ");
                patch_put_path(&o, "", old_path);
                text_append_str(&o, copy ? "\ncopy to " : "\nrename to ");
                patch_put_path(&o, "", path);
                text_append_str(&o, "\n");
            }
            text_append_str(&o, "--- ");
            patch_put_path(&o, "a/", a);
            text_append_str(&o, "\n+++ ");
            patch_put_path(&o, "b/", path);
            text_append_str(&o, "\n");
        }
    } else {
        // Applied in reverse to the working-tree file `path`.
        text_append_str(&o, "diff --git ");
        patch_put_path(&o, "a/", path);
        text_append_str(&o, " ");
        patch_put_path(&o, "b/", path);
        text_append_str(&o, "\n");
        if (is_del) {
            // The file is gone from the working tree: reversing a deletion re-creates it with the selected lines.
            putf(&o, "deleted file mode %o\n--- ", mode_or_default(f->old_mode));
            patch_put_path(&o, "a/", path);
            text_append_str(&o, "\n+++ /dev/null\n");
        } else {
            text_append_str(&o, "--- ");
            patch_put_path(&o, "a/", path);
            text_append_str(&o, "\n+++ ");
            patch_put_path(&o, "b/", path);
            text_append_str(&o, "\n");
        }
    }

    // Hunks.
    Vec<PatchOp> ops = {};
    i64 delta = 0;          // stage: post - pre so far; discard: pre - post so far
    u32 emitted = 0;
    for (u32 h = 0; h < f->hunks.count; ++h) {
        u32 b, e;
        hunk_range(f, h, &b, &e);
        ops.count = 0;
        bool change = false;
        for (u32 i = b; i < e; ++i) {
            const DiffLine* l = &f->lines.data[i];
            const bool sel = diff_sel_get(s, i);
            PatchOp op = { i, false, false, line_noeol(f, i, e) };
            if (l->kind == DL_CONTEXT) {
                op.pre = op.post = true;
            } else if (l->kind == DL_DEL) {
                if (mode == PM_STAGE) op.pre = true, op.post = !sel;
                else if (sel) op.pre = true;
                else continue;
            } else if (l->kind == DL_ADD) {
                if (mode == PM_DISCARD) op.post = true, op.pre = !sel;
                else if (sel) op.post = true;
                else continue;
            } else {
                continue;
            }
            if (op.pre != op.post) change = true;
            vec_push(&ops, op);
        }
        u32 pre_n = 0, post_n = 0, last_pre = ~0u, last_post = ~0u;
        for (u32 k = 0; k < ops.count; ++k) {
            if (ops.data[k].pre) ++pre_n, last_pre = k;
            if (ops.data[k].post) ++post_n, last_post = k;
        }
        if (!change) {
            continue;
        }
        // Line positions: the side that keeps the original lines is exact; the other follows from the delta.
        const DiffHunk* hk = &f->hunks.data[h];
        u32 pre_start, post_start;
        if (mode == PM_STAGE) {
            pre_start = hk->old_start;
            const i64 base = (i64)pre_start + delta;
            const i64 v = pre_n == 0 ? base + (post_n ? 1 : 0) : base - (post_n ? 0 : 1);
            post_start = v < 0 ? 0 : (u32)v;
            delta += (i64)post_n - (i64)pre_n;
        } else {
            post_start = hk->new_start;
            const i64 base = (i64)post_start + delta;
            const i64 v = post_n == 0 ? base + (pre_n ? 1 : 0) : base - (pre_n ? 0 : 1);
            pre_start = v < 0 ? 0 : (u32)v;
            delta += (i64)pre_n - (i64)post_n;
        }
        putf(&o, "@@ -%u,%u +%u,%u @@\n", pre_start, pre_n, post_start, post_n);
        for (u32 k = 0; k < ops.count; ++k) {
            const PatchOp* op = &ops.data[k];
            // A source line without a newline keeps that only where it is still the last line of its image.
            bool pre_noeol = op->noeol, post_noeol = op->noeol;
            if (mode == PM_STAGE) post_noeol = op->noeol && k == last_post;
            else pre_noeol = op->noeol && k == last_pre;
            if (op->pre && op->post) {
                if (pre_noeol == post_noeol) {
                    put_line(&o, ' ', f, op->line, pre_noeol);
                } else {
                    put_line(&o, '-', f, op->line, pre_noeol);
                    put_line(&o, '+', f, op->line, post_noeol);
                }
            } else if (op->pre) {
                put_line(&o, '-', f, op->line, pre_noeol);
            } else {
                put_line(&o, '+', f, op->line, post_noeol);
            }
        }
        ++emitted;
    }
    vec_free(&ops);
    if (!emitted) {
        vec_free(&o);
        return true;
    }
    vec_free(out);
    *out = o;
    return true;
}

bool patch_build_stage(const DiffFile* f, const DiffSelection* s, Vec<char>* out, Err* err) {
    return build(f, s, PM_STAGE, out, err);
}

bool patch_build_discard(const DiffFile* f, const DiffSelection* s, Vec<char>* out, Err* err) {
    return build(f, s, PM_DISCARD, out, err);
}
