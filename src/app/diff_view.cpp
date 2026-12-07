#include "app/diff_view.h"
#include "app/image_view.h"
#include "app/settings.h"
#include "app/widgets.h"
#include "ce/editor_files.h"
#include "imgui_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {
// Geometry of one frame of the view (screen coordinates).
struct DiffGeom {
    f32 cw, rh, ty;             // character advance, row height, text offset in a row
    f32 num_w, sign_w, pad;     // line number column, "+/-" column (unified), text padding
    f32 x0, y0;                 // left edge of the view, top of row 0 (scrolled)
    f32 vis_w, vis_h, top;      // visible area
    f32 side_w;                 // unified: vis_w; split: one side
    f32 gutter_w;               // per side: numbers (+ sign column in unified)
    f32 scroll_x;
    bool split;
    u32 tab;
};
}  // namespace

static bool s_dragging;         // some diff view is selecting with the mouse: keep rendering for auto-scroll

// ---- text columns ---------------------------------------------------------------------------------

static u32 cp_bytes(const char* p, const char* e) {
    unsigned int c;
    const int n = ImTextCharFromUtf8(&c, p, e);
    return n > 0 ? (u32)n : 1;
}
static u32 next_col(u32 col, char c, u32 tab) { return c == '\t' ? (col / tab + 1) * tab : col + 1; }

// Display width of a line; *simple = ASCII without tabs (one column per byte).
static u32 cols_of(const char* s, u32 len, u32 tab, bool* simple) {
    u32 col = 0;
    bool ascii = true;
    for (const char *p = s, *e = s + len; p < e;) {
        const u8 ch = (u8)*p;
        if (ch >= 0x80 || ch == '\t') ascii = false;
        col = next_col(col, *p, tab);
        p += ch < 0x80 ? 1 : cp_bytes(p, e);
    }
    *simple = ascii;
    return col;
}

static u32 col_at_byte(const char* s, u32 len, u32 tab, u32 byte, bool simple) {
    if (byte > len) byte = len;
    if (simple) return byte;
    u32 col = 0;
    for (const char *p = s, *e = s + byte; p < e; p += cp_bytes(p, s + len)) col = next_col(col, *p, tab);
    return col;
}

// Byte offset of the character boundary nearest to visual column `col`.
static u32 byte_at_col(const char* s, u32 len, u32 tab, f32 col, bool simple) {
    if (simple) {
        if (col < 0.5f) return 0;
        return col + 0.5f >= (f32)len ? len : (u32)(col + 0.5f);
    }
    u32 c = 0;
    const char *p = s, *e = s + len;
    while (p < e) {
        const u32 n = next_col(c, *p, tab);
        if (col < ((f32)c + (f32)n) * 0.5f) break;
        c = n;
        p += cp_bytes(p, e);
    }
    return (u32)(p - s);
}

// The visible columns [from, to) of a line with tabs as spaces and control characters as '?'.
static u32 expand(const char* s, u32 len, u32 tab, u32 from, u32 to, char* out, u32 cap, bool simple) {
    u32 n = 0, col = 0;
    const char* p = s;
    if (simple) {                       // column == byte: start at `from` instead of scanning to it
        col = from < len ? from : len;
        p = s + col;
    }
    for (const char* e = s + len; p < e && col < to;) {
        const u32 b = cp_bytes(p, e), nc = next_col(col, *p, tab);
        if (nc > from) {
            const u8 ch = (u8)*p;
            if (ch == '\t' || ch < 0x20 || ch == 0x7F) {
                for (u32 c = col > from ? col : from; c < nc && c < to && n < cap; ++c) out[n++] = ch == '\t' ? ' ' : '?';
            } else if (n + b <= cap) {
                memcpy(out + n, p, b);
                n += b;
            }
        }
        col = nc;
        p += b;
    }
    return n;
}

// expand() drawn in runs of one syntax color at (pos.x + column * cw, pos.y). sp[0, ns) = line-relative byte ranges
// sorted by start (gaps and HL_TEXT use `base`).
static void draw_syntax(ImDrawList* dl, ImVec2 pos, f32 cw, const char* s, u32 len, u32 tab, u32 from, u32 to, bool simple,
                        const HlSpan* sp, u32 ns, ImU32 base) {
    static char buf[16384];
    const u32 cap = sizeof(buf);
    u32 n = 0, col = 0, si = 0, run_n = 0, run_col = 0;
    ImU32 run_c = 0;
    const char* p = s;
    if (simple) {
        col = from < len ? from : len;
        p = s + col;
    }
    for (const char* e = s + len; p < e && col < to;) {
        const u32 b = cp_bytes(p, e), nc = next_col(col, *p, tab);
        if (nc > from) {
            const u32 off = (u32)(p - s);
            while (si < ns && (u64)sp[si].start + sp[si].len <= off) ++si;
            ImU32 c = base;
            if (si < ns && sp[si].start <= off && sp[si].cls != HL_TEXT && sp[si].cls < HL_CLASS_COUNT) c = g_diffc.syntax[sp[si].cls];
            if (c != run_c) {
                if (n > run_n) dl->AddText(ImVec2(pos.x + (f32)run_col * cw, pos.y), run_c, buf + run_n, buf + n);
                run_n = n;
                run_c = c;
                run_col = col > from ? col : from;
            }
            const u8 ch = (u8)*p;
            if (ch == '\t' || ch < 0x20 || ch == 0x7F) {
                for (u32 k = col > from ? col : from; k < nc && k < to && n < cap; ++k) buf[n++] = ch == '\t' ? ' ' : '?';
            } else if (n + b <= cap) {
                memcpy(buf + n, p, b);
                n += b;
            }
        }
        col = nc;
        p += b;
    }
    if (n > run_n) dl->AddText(ImVec2(pos.x + (f32)run_col * cw, pos.y), run_c, buf + run_n, buf + n);
}

// A line's text without the trailing '\r' of CRLF files (bounds-checked against the text buffer).
static const char* line_text(const DiffFile* f, u32 line, u32* len, bool* crlf) {
    const DiffLine& l = f->lines.data[line];
    *crlf = false;
    if (l.text >= f->text.count) { *len = 0; return ""; }
    u32 n = l.len;
    if (n > f->text.count - l.text) n = f->text.count - l.text;
    const char* s = f->text.data + l.text;
    if (n && s[n - 1] == '\r') { --n; *crlf = true; }
    *len = n;
    return s;
}

static u8 kind_of(const DiffFile* f, u32 line) { return line < f->lines.count ? f->lines.data[line].kind : (u8)DL_CONTEXT; }

// Changed words of line `s` against its paired -/+ line: what differs after the common prefix / suffix, widened to
// whole words; stored as columns in `li` (left empty when the lines have too little in common).
static void changed_words(const DiffFile* f, const char* s, u32 len, bool simple, u32 pair, u32 tab, DiffViewLineInfo* li) {
    u32 plen;
    bool pcr;
    const char* p = line_text(f, pair, &plen, &pcr);
    u32 pre = 0, suf = 0;
    while (pre < len && pre < plen && s[pre] == p[pre]) ++pre;
    while (pre > 0 && pre < len && ((u8)s[pre] & 0xC0) == 0x80) --pre;
    while (suf < len - pre && suf < plen - pre && s[len - 1 - suf] == p[plen - 1 - suf]) ++suf;
    while (suf > 0 && ((u8)s[len - suf] & 0xC0) == 0x80) --suf;
    if (pre + suf >= len || (u64)(pre + suf) * 3 < (u64)(len > plen ? len : plen)) return;
    // Whole words: a change inside an identifier marks the identifier ("foo_bar" -> "foo_baz").
    auto word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || (u8)c >= 0x80; };
    while (pre > 0 && word(s[pre - 1]) && word(s[pre])) --pre;
    while (suf > 0 && word(s[len - suf - 1]) && word(s[len - suf])) --suf;
    li->emph_c0 = col_at_byte(s, len, tab, pre, simple);
    li->emph_c1 = col_at_byte(s, len, tab, len - suf, simple);
}

// The line's cached layout; computed on the spot (without emphasis) when the cache couldn't be allocated.
static DiffViewLineInfo info_of(const DiffViewState* st, u32 line, const char* s, u32 len, u32 tab) {
    if (line < st->info.count) return st->info.data[line];
    DiffViewLineInfo li = {};
    li.cols = cols_of(s, len, tab, &li.simple);
    return li;
}

// ---- layout cache -------------------------------------------------------------------------------------

static void push_row(DiffViewState* st, u32 left, u32 right) {
    const DiffViewRow r = { left, right };
    vec_push(&st->rows, r);
}

static void build(DiffViewState* st, const DiffFile* f, bool split, u32 tab) {
    const u32 n = f->lines.count;
    st->rows.count = 0;
    st->partner.count = 0;
    vec_reserve(&st->rows, n + 1);
    if (vec_reserve(&st->partner, n)) {
        st->partner.count = n;
        for (u32 i = 0; i < n; ++i) st->partner.data[i] = DIFF_VIEW_NONE;
    }
    Vec<u32> dels = {}, adds = {};
    for (u32 i = 0; i < n;) {
        const u8 k = f->lines.data[i].kind;
        if (k != DL_DEL && k != DL_ADD) {
            if (k != DL_NO_NEWLINE) push_row(st, i, i);
            ++i;
            continue;
        }
        // One change block: removed lines, then added lines ("\ No newline" markers stay with their line).
        dels.count = adds.count = 0;
        u32 j = i;
        for (; j < n; ++j) {
            const u8 kj = f->lines.data[j].kind;
            if (kj == DL_DEL && !adds.count) vec_push(&dels, j);
            else if (kj == DL_ADD) vec_push(&adds, j);
            else if (kj != DL_NO_NEWLINE) break;
        }
        const u32 pairs = dels.count < adds.count ? dels.count : adds.count;
        if (st->partner.count == n)
            for (u32 x = 0; x < pairs; ++x) {
                st->partner.data[dels.data[x]] = adds.data[x];
                st->partner.data[adds.data[x]] = dels.data[x];
            }
        if (split) {
            const u32 m = dels.count > adds.count ? dels.count : adds.count;
            for (u32 x = 0; x < m; ++x)
                push_row(st, x < dels.count ? dels.data[x] : DIFF_VIEW_NONE, x < adds.count ? adds.data[x] : DIFF_VIEW_NONE);
        } else {
            for (u32 x = 0; x < dels.count; ++x) push_row(st, dels.data[x], dels.data[x]);
            for (u32 x = 0; x < adds.count; ++x) push_row(st, adds.data[x], adds.data[x]);
        }
        i = j > i ? j : i + 1;
    }
    vec_free(&dels);
    vec_free(&adds);

    st->info.count = 0;
    if (n && vec_reserve(&st->info, n)) {
        st->info.count = n;
        memset(st->info.data, 0, (size_t)n * sizeof(DiffViewLineInfo));
    }
    const bool have_info = st->info.count == n;
    // Syntax colors: the old side (context + removed lines) and the new side (context + added lines) carry their own
    // lexer state (a removed "/*" must not turn the following context into a comment on the new side). A hunk starts
    // mid-file, so its state starts clean.
    st->spans.count = 0;
    u8 lang = have_info ? editor_lang_for_path(diff_str(f, f->path)) : (u8)HL_NONE;
    HlLineState lex_old = {}, lex_new = {};
    u32 max_cols = 0, max_no = 0;
    for (u32 i = 0; i < n; ++i) {
        const DiffLine& l = f->lines.data[i];
        if (l.kind == DL_NO_NEWLINE) continue;
        u32 len;
        bool crlf, simple;
        const char* s = line_text(f, i, &len, &crlf);
        const u32 cols = cols_of(s, len, tab, &simple);
        if (have_info) {
            DiffViewLineInfo* li = &st->info.data[i];
            li->cols = cols;
            li->simple = simple;
            if (i < st->partner.count && st->partner.data[i] != DIFF_VIEW_NONE) changed_words(f, s, len, simple, st->partner.data[i], tab, li);
        }
        if (lang != HL_NONE) {
            if (l.kind == DL_HUNK) {
                lex_old = lex_new = HlLineState{};
            } else {
                const bool same = hl_state_eq(lex_old, lex_new);
                HlLineState* lex = l.kind == DL_DEL ? &lex_old : &lex_new;
                const u32 s0 = st->spans.count;
                HlLineState next = {};
                if (hl_lex_line(lang, s, len, *lex, &next, 0, &st->spans)) {
                    *lex = next;
                    st->info.data[i].span0 = s0;
                    st->info.data[i].span_n = st->spans.count - s0;
                    if (l.kind == DL_CONTEXT) {
                        if (same) lex_old = next;
                        else if (hl_lex_line(lang, s, len, lex_old, &next, 0, nullptr)) lex_old = next;
                    }
                } else {                // out of memory: the rest stays plain text
                    st->spans.count = s0;
                    lang = HL_NONE;
                }
            }
        }
        const u32 c = cols + (crlf ? 5 : 0);
        if (c > max_cols) max_cols = c;
        if (l.old_no > max_no) max_no = l.old_no;
        if (l.new_no > max_no) max_no = l.new_no;
    }
    st->max_cols = max_cols + 3;
    u32 digits = 1;
    for (u32 v = max_no; v >= 10; v /= 10) ++digits;
    st->digits = digits < 2 ? 2 : digits;
}

static void clear_interaction(DiffViewState* st) {
    st->dragging = st->has_sel = st->selecting = false;
    st->hover_row = -1;
}

void diff_view_reset(DiffViewState* st) {
    clear_interaction(st);
    st->key_file = st->key_lines = st->key_text = nullptr;
    st->rows.count = 0;
    st->info.count = 0;
    st->spans.count = 0;
}

void diff_view_free(DiffViewState* st) {
    vec_free(&st->rows);
    vec_free(&st->partner);
    vec_free(&st->info);
    vec_free(&st->spans);
    *st = {};
}

// ---- placeholders -------------------------------------------------------------------------------------

static void placeholder(const char* id, const DiffViewOpts* o, ImVec2 size) {
    const DiffFile* f = o->file;
    ImGui::PushID(id);
    ImGui::BeginChild("##placeholder", size);
    UiEmptyAction show = { "Show the diff anyway", "Large diffs can make the app slow", nullptr, ICON_FILE };
    char text[128];
    if (!f) {
        ui_empty_state(ICON_FILE, "No file selected", nullptr, nullptr, 0);
    } else if (f->too_large) {
        if (ui_empty_state(ICON_FILE, "This diff is too large to display", "The change is over the size limit for diffs.", &show,
                           o->show_anyway ? 1 : 0) == 0)
            o->show_anyway(o->user);
    } else if (f->binary) {
        ui_empty_state(ICON_FILE, "This binary file has changed", "Binary files are not shown as text.", nullptr, 0);
    } else if (f->submodule) {
        ui_empty_state(ICON_REPO, "Submodule changed", "The submodule points to another commit.", nullptr, 0);
    } else if (f->old_mode && f->new_mode && f->old_mode != f->new_mode) {
        snprintf(text, sizeof(text), "File mode changed from %06o to %06o.", f->old_mode, f->new_mode);
        ui_empty_state(ICON_FILE, "Only the file mode changed", text, nullptr, 0);
    } else if (f->status == DFS_RENAMED || f->status == DFS_COPIED) {
        snprintf(text, sizeof(text), "From %s", diff_str(f, f->old_path));
        ui_empty_state(ICON_FILE, f->status == DFS_RENAMED ? "Renamed without changes" : "Copied without changes", text, nullptr, 0);
    } else if (f->status == DFS_ADDED || f->status == DFS_UNTRACKED) {
        ui_empty_state(ICON_FILE, "This file is empty", nullptr, nullptr, 0);
    } else if (f->status == DFS_DELETED) {
        ui_empty_state(ICON_FILE, "This empty file was deleted", nullptr, nullptr, 0);
    } else {
        ui_empty_state(ICON_FILE, "No changes to show",
                       g_settings.diff_hide_whitespace ? "Whitespace changes are hidden (Hide whitespace)." : nullptr, nullptr, 0);
    }
    ImGui::EndChild();
    ImGui::PopID();
}

// ---- drawing ------------------------------------------------------------------------------------------

static u32 hunk_of_line(const DiffFile* f, u32 line) {
    u32 lo = 0, hi = f->hunks.count;
    while (lo < hi) {       // last hunk with first_line <= line
        const u32 mid = (lo + hi) / 2;
        if (f->hunks.data[mid].first_line <= line) lo = mid + 1;
        else hi = mid;
    }
    return lo ? lo - 1 : DIFF_VIEW_NONE;
}

static bool line_selected(const DiffViewOpts* o, const DiffViewState* st, u32 line, u32 row, u8 side) {
    if (!o->selectable) return true;
    if (st->dragging && side == st->drag_side) {
        const u32 a = st->drag_anchor < st->drag_cur ? st->drag_anchor : st->drag_cur;
        const u32 b = st->drag_anchor < st->drag_cur ? st->drag_cur : st->drag_anchor;
        if (row >= a && row <= b) return st->drag_value;
    }
    return o->sel.is_selected ? o->sel.is_selected(o->sel.user, line) : true;
}

static u8 hunk_check(const DiffViewOpts* o, const DiffViewState* st, u32 hunk) {
    const DiffFile* f = o->file;
    if (hunk >= f->hunks.count) return CHECK_OFF;
    const DiffHunk& h = f->hunks.data[hunk];
    u32 on = 0, total = 0;
    const u32 end = h.first_line + h.line_count < f->lines.count ? h.first_line + h.line_count : f->lines.count;
    for (u32 l = h.first_line + 1; l < end; ++l) {
        const u8 k = f->lines.data[l].kind;
        if (k != DL_ADD && k != DL_DEL) continue;
        ++total;
        if (line_selected(o, st, l, DIFF_VIEW_NONE, 0xFF)) ++on;
    }
    return on == 0 ? CHECK_OFF : on == total ? CHECK_ON : CHECK_MIXED;
}

static u32 side_line(const DiffViewState* st, u32 row, u8 side) {
    if (row >= st->rows.count) return DIFF_VIEW_NONE;
    return side ? st->rows.data[row].right : st->rows.data[row].left;
}

static f32 side_x(const DiffGeom& g, u8 side) { return g.x0 + (side ? g.side_w + 1.0f : 0.0f); }
static f32 text_x(const DiffGeom& g, u8 side) { return side_x(g, side) + g.gutter_w + g.pad - g.scroll_x; }

static void draw_number(ImDrawList* dl, const DiffGeom& g, f32 right, f32 y, u32 no, ImU32 col) {
    if (!no) return;
    char buf[16];
    const int n = snprintf(buf, sizeof(buf), "%u", no);
    dl->AddText(ImVec2(floorf(right - g.pad - (f32)n * g.cw), y + g.ty), col, buf, buf + n);
}

// Backgrounds, gutter, line numbers of one side of a row (unified: the whole row).
static void draw_row_side(ImDrawList* dl, const DiffViewOpts* o, const DiffViewState* st, const DiffGeom& g, u32 row, u8 side, f32 y) {
    const DiffFile* f = o->file;
    const u32 line = side_line(st, row, side);
    const f32 x = side_x(g, side), xr = x + g.side_w;
    if (line == DIFF_VIEW_NONE) {
        dl->AddRectFilled(ImVec2(x, y), ImVec2(xr, y + g.rh), g_diffc.filler_bg);
        return;
    }
    const DiffLine& l = f->lines.data[line];
    const bool hov_gutter = o->selectable && st->hover_row == (i32)row && st->hover_side == side && st->hover_gutter;
    if (l.kind == DL_HUNK) return;     // drawn across the row by draw_hunk_row
    const bool change = l.kind == DL_ADD || l.kind == DL_DEL;
    const bool sel = change && line_selected(o, st, line, row, side);
    const bool add = l.kind == DL_ADD;
    ImU32 bg = 0, gutter = g_diffc.gutter_bg;
    if (change) {
        bg = sel ? (add ? g_diffc.add_bg : g_diffc.del_bg) : (add ? g_diffc.add_bg_off : g_diffc.del_bg_off);
        gutter = sel ? (add ? g_diffc.add_gutter : g_diffc.del_gutter) : g_diffc.gutter_bg;
    }
    if (bg) dl->AddRectFilled(ImVec2(x + g.gutter_w, y), ImVec2(xr, y + g.rh), bg);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + g.gutter_w, y + g.rh), gutter);
    if (change && hov_gutter) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + g.gutter_w, y + g.rh), g_diffc.hover_gutter);
    if (change && o->selectable && sel) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + ui_px(2), y + g.rh), g_diffc.sel_marker);
    const ImU32 num_col = change && sel ? g_diffc.text : g_diffc.dim;
    if (g.split) {
        draw_number(dl, g, x + g.num_w, y, side ? l.new_no : l.old_no, num_col);
    } else {
        draw_number(dl, g, x + g.num_w, y, l.old_no, num_col);
        draw_number(dl, g, x + g.num_w * 2.0f, y, l.new_no, num_col);
        if (change) {
            const char* sign = add ? "+" : "-";
            dl->AddText(ImVec2(floorf(x + g.num_w * 2.0f + (g.sign_w - g.cw) * 0.5f), y + g.ty),
                        sel ? (add ? g_diffc.add_sign : g_diffc.del_sign) : g_diffc.faint, sign);
        }
    }
}

static void draw_hunk_row(ImDrawList* dl, const DiffViewOpts* o, const DiffViewState* st, const DiffGeom& g, u32 row, f32 y) {
    const u32 line = st->rows.data[row].left;
    const f32 xr = g.x0 + g.vis_w;
    dl->AddRectFilled(ImVec2(g.x0, y), ImVec2(xr, y + g.rh), g_diffc.hunk_bg);
    if (o->selectable) {
        if (st->hover_row == (i32)row) dl->AddRectFilled(ImVec2(g.x0, y), ImVec2(g.x0 + g.gutter_w, y + g.rh), g_diffc.hover_gutter);
        const f32 box = fminf(ui_px(11), g.rh - ui_px(4));
        const u8 state = hunk_check(o, st, hunk_of_line(o->file, line));
        ui_draw_check(dl, ImVec2(floorf(g.x0 + (g.gutter_w - box) * 0.5f), floorf(y + (g.rh - box) * 0.5f)), box, state,
                      st->hover_row == (i32)row);
    }
}

// Text of one side of a row (inside the side's text clip rect): selection, changed words, text, markers.
static void draw_row_text(ImDrawList* dl, const DiffViewOpts* o, const DiffViewState* st, const DiffGeom& g, u32 row, u8 side, f32 y,
                          u32 from, u32 to) {
    const DiffFile* f = o->file;
    const u32 line = side_line(st, row, side);
    if (line == DIFF_VIEW_NONE) return;
    const DiffLine& l = f->lines.data[line];
    if (l.kind == DL_HUNK && side) return;      // split: the header is drawn once from the left side
    u32 len;
    bool crlf;
    const char* s = line_text(f, line, &len, &crlf);
    const DiffViewLineInfo li = info_of(st, line, s, len, g.tab);
    const f32 tx = text_x(g, side);

    if (st->has_sel && st->sel_side == side) {
        u32 ar = st->sel_anchor_row, ac = st->sel_anchor_col, cr = st->sel_caret_row, cc = st->sel_caret_col;
        if (cr < ar || (cr == ar && cc < ac)) { u32 t = ar; ar = cr; cr = t; t = ac; ac = cc; cc = t; }
        if (row >= ar && row <= cr && !(ar == cr && ac == cc)) {
            const u32 c0 = row == ar ? col_at_byte(s, len, g.tab, ac, li.simple) : 0;
            const f32 c1 = row == cr ? (f32)col_at_byte(s, len, g.tab, cc, li.simple) : (f32)li.cols + 0.6f;
            if (c1 > (f32)c0) dl->AddRectFilled(ImVec2(tx + (f32)c0 * g.cw, y), ImVec2(tx + c1 * g.cw, y + g.rh), g_diffc.text_sel_bg);
        }
    }
    const bool change = l.kind == DL_ADD || l.kind == DL_DEL;
    if (change && li.emph_c1 > li.emph_c0 && line_selected(o, st, line, row, side))
        dl->AddRectFilled(ImVec2(tx + (f32)li.emph_c0 * g.cw, y + 1.0f), ImVec2(tx + (f32)li.emph_c1 * g.cw, y + g.rh - 1.0f),
                          l.kind == DL_ADD ? g_diffc.add_emph : g_diffc.del_emph, ui_px(2));

    const bool dimmed = change && !line_selected(o, st, line, row, side);
    const ImU32 col = l.kind == DL_HUNK ? g_diffc.hunk_text : dimmed ? g_diffc.dim : g_diffc.text;
    if (l.kind != DL_HUNK && !dimmed && li.span_n && (u64)li.span0 + li.span_n <= st->spans.count) {
        draw_syntax(dl, ImVec2(tx, y + g.ty), g.cw, s, len, g.tab, from, to, li.simple, st->spans.data + li.span0, li.span_n, col);
    } else {
        static char buf[16384];
        const u32 n = expand(s, len, g.tab, from, to, buf, sizeof(buf), li.simple);
        if (n) dl->AddText(ImVec2(tx + (f32)from * g.cw, y + g.ty), col, buf, buf + n);
    }

    // Markers after the text: CRLF on changed lines, "no newline at end of file".
    f32 mx = tx + (f32)li.cols * g.cw + g.cw * 0.6f;
    if (crlf && change) {
        const f32 fs = floorf(ImGui::GetFontSize() * 0.72f);
        const ImVec2 ts = g_fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.0f, "CRLF");
        const f32 ph = ts.y + ui_px(2), py = floorf(y + (g.rh - ph) * 0.5f);
        dl->AddRect(ImVec2(mx, py), ImVec2(mx + ts.x + ui_px(6), py + ph), g_diffc.faint, ui_px(2));
        dl->AddText(g_fonts.mono, fs, ImVec2(mx + ui_px(3), py + ui_px(1)), g_diffc.faint, "CRLF");
        mx += ts.x + ui_px(12);
    }
    if (line + 1 < f->lines.count && f->lines.data[line + 1].kind == DL_NO_NEWLINE) {
        const f32 r = floorf(g.rh * 0.26f);
        const ImVec2 c(floorf(mx + r), floorf(y + g.rh * 0.5f));
        const ImU32 mc = l.kind == DL_ADD ? g_diffc.add_sign : l.kind == DL_DEL ? g_diffc.del_sign : g_diffc.dim;
        dl->AddCircle(c, r, mc, 16, 1.4f);
        dl->AddLine(ImVec2(c.x - r * 0.7f, c.y + r * 0.7f), ImVec2(c.x + r * 0.7f, c.y - r * 0.7f), mc, 1.4f);
        const ImVec2 mp = ImGui::GetIO().MousePos;
        if (ImGui::IsWindowHovered() && fabsf(mp.x - c.x) <= r + 2.0f && fabsf(mp.y - c.y) <= r + 2.0f)
            theme_tooltip("No newline at end of file");
    }
}

// ---- mouse ---------------------------------------------------------------------------------------------

namespace {
struct DiffHit {
    u32 row;
    u8 side;
    bool gutter;
    f32 col;                    // visual column in the text (may be negative / past the end)
};
}  // namespace

static DiffHit hit_test(const DiffViewState* st, const DiffGeom& g, ImVec2 mp) {
    DiffHit h = {};
    const f32 fr = floorf((mp.y - g.y0) / g.rh);
    h.row = fr < 0.0f ? 0 : (u32)fr;
    if (h.row >= st->rows.count) h.row = st->rows.count ? st->rows.count - 1 : 0;
    h.side = g.split && mp.x >= g.x0 + g.side_w ? 1 : 0;
    const f32 sx = side_x(g, h.side);
    h.gutter = mp.x < sx + g.gutter_w;
    h.col = (mp.x - text_x(g, h.side)) / g.cw;
    return h;
}

static u32 hit_byte(const DiffFile* f, const DiffViewState* st, const DiffGeom& g, const DiffHit& h, u8 side) {
    const u32 line = side_line(st, h.row, side);
    if (line == DIFF_VIEW_NONE) return 0;
    u32 len;
    bool crlf;
    const char* s = line_text(f, line, &len, &crlf);
    const bool simple = line < st->info.count && st->info.data[line].simple;
    return byte_at_col(s, len, g.tab, h.col, simple);
}

static void copy_text(const DiffFile* f, const DiffViewState* st) {
    u32 ar, ac, cr, cc;
    const u8 side = st->has_sel ? st->sel_side : st->hover_side;
    if (st->has_sel && !(st->sel_anchor_row == st->sel_caret_row && st->sel_anchor_col == st->sel_caret_col)) {
        ar = st->sel_anchor_row; ac = st->sel_anchor_col; cr = st->sel_caret_row; cc = st->sel_caret_col;
        if (cr < ar || (cr == ar && cc < ac)) { u32 t = ar; ar = cr; cr = t; t = ac; ac = cc; cc = t; }
    } else if (st->hover_row >= 0) {
        ar = cr = (u32)st->hover_row;
        ac = 0;
        cc = 0xFFFFFFFFu;
    } else {
        return;
    }
    Vec<char> out = {};
    bool first = true;
    for (u32 r = ar; r <= cr && r < st->rows.count; ++r) {
        const u32 line = side_line(st, r, side);
        if (line == DIFF_VIEW_NONE || kind_of(f, line) == DL_HUNK) continue;
        u32 len;
        bool crlf;
        const char* s = line_text(f, line, &len, &crlf);
        u32 b0 = r == ar ? ac : 0, b1 = r == cr ? cc : len;
        if (b1 > len) b1 = len;
        if (b0 > b1) b0 = b1;
        if (!first) vec_push(&out, '\n');
        first = false;
        if (vec_reserve(&out, out.count + (b1 - b0) + 1)) {
            memcpy(out.data + out.count, s + b0, b1 - b0);
            out.count += b1 - b0;
        }
    }
    vec_push(&out, '\0');
    if (out.data) ImGui::SetClipboardText(out.data);
    vec_free(&out);
}

static void handle_mouse(const DiffViewOpts* o, DiffViewState* st, const DiffGeom& g, bool hovered, bool activated, bool active) {
    const DiffFile* f = o->file;
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mp = io.MousePos;
    const DiffHit h = hit_test(st, g, mp);
    const bool inside = hovered && mp.y >= g.top && mp.y < g.top + g.vis_h && (f32)h.row * g.rh + g.y0 <= mp.y &&
                        mp.y < g.y0 + (f32)st->rows.count * g.rh;
    st->hover_row = -1;
    if (inside) {
        const u32 line = side_line(st, h.row, h.side);
        const u8 k = line == DIFF_VIEW_NONE ? (u8)DL_CONTEXT : kind_of(f, line);
        const bool on_change = line != DIFF_VIEW_NONE && (k == DL_ADD || k == DL_DEL);
        st->hover_row = (i32)h.row;
        st->hover_side = h.side;
        st->hover_gutter = h.gutter;
        if (o->selectable && (k == DL_HUNK || (h.gutter && on_change))) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        else if (!h.gutter && k != DL_HUNK) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        if (activated) {
            if (o->selectable && k == DL_HUNK) {
                const u32 hunk = hunk_of_line(f, line);
                if (hunk != DIFF_VIEW_NONE && o->sel.toggle_hunk) o->sel.toggle_hunk(o->sel.user, hunk);
                st->has_sel = false;
            } else if (o->selectable && h.gutter && on_change) {
                st->dragging = true;
                st->drag_side = h.side;
                st->drag_anchor = st->drag_cur = h.row;
                st->drag_value = !(o->sel.is_selected ? o->sel.is_selected(o->sel.user, line) : true);
                st->has_sel = false;
            } else {
                const u32 b = hit_byte(f, st, g, h, h.side);
                if (io.KeyShift && st->has_sel && st->sel_side == h.side) {
                    st->sel_caret_row = h.row;
                    st->sel_caret_col = b;
                } else {
                    st->has_sel = true;
                    st->sel_side = h.side;
                    st->sel_anchor_row = st->sel_caret_row = h.row;
                    st->sel_anchor_col = st->sel_caret_col = b;
                }
                st->selecting = true;
            }
        }
    }
    if (active && (st->dragging || st->selecting)) {
        if (st->dragging) st->drag_cur = h.row;
        if (st->selecting) {
            DiffHit hs = h;
            st->sel_caret_row = hs.row;
            st->sel_caret_col = hit_byte(f, st, g, hs, st->sel_side);
        }
        // Auto-scroll while the mouse is above / below / right of the view.
        if (mp.y < g.top) ImGui::SetScrollY(ImGui::GetScrollY() - g.rh * ceilf((g.top - mp.y) / g.rh));
        else if (mp.y > g.top + g.vis_h) ImGui::SetScrollY(ImGui::GetScrollY() + g.rh * ceilf((mp.y - g.top - g.vis_h) / g.rh));
        if (st->selecting && mp.x > g.x0 + g.vis_w) ImGui::SetScrollX(ImGui::GetScrollX() + g.cw * 4.0f);
        else if (st->selecting && mp.x < side_x(g, st->sel_side) + g.gutter_w) ImGui::SetScrollX(ImGui::GetScrollX() - g.cw * 4.0f);
        s_dragging = true;
    }
    if (!active) {
        if (st->dragging) {
            const u32 a = st->drag_anchor < st->drag_cur ? st->drag_anchor : st->drag_cur;
            const u32 b = st->drag_anchor < st->drag_cur ? st->drag_cur : st->drag_anchor;
            for (u32 r = a; r <= b && r < st->rows.count; ++r) {
                const u32 line = side_line(st, r, st->drag_side);
                const u8 k = kind_of(f, line);
                if (line != DIFF_VIEW_NONE && (k == DL_ADD || k == DL_DEL) && o->sel.set_line) o->sel.set_line(o->sel.user, line, st->drag_value);
            }
        }
        st->dragging = st->selecting = false;
    }
}

// ---- view ---------------------------------------------------------------------------------------------------

void diff_view_draw(const char* id, const DiffViewOpts* o, DiffViewState* st, ImVec2 size) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0.0f) size.x = fmaxf(avail.x + size.x, 1.0f);
    if (size.y <= 0.0f) size.y = fmaxf(avail.y + size.y, 1.0f);
    const DiffFile* f = o->file;
    if (f && f->binary && o->image && image_is_image_path(o->image->path)) {
        image_diff_draw(id, o->image, f->status, size);
        return;
    }
    if (!f || f->binary || f->too_large || !f->lines.count) {
        placeholder(id, o, size);
        return;
    }
    const u32 tab = o->tab_size ? o->tab_size : g_settings.diff_tab_size ? g_settings.diff_tab_size : 4;
    if (st->key_file != f || st->key_lines != f->lines.data || st->key_text != f->text.data || st->key_count != f->lines.count ||
        st->key_split != o->split || st->key_tab != tab) {
        if (st->key_file != f || st->key_lines != f->lines.data || st->key_split != o->split) clear_interaction(st);
        build(st, f, o->split, tab);
        st->key_file = f;
        st->key_lines = f->lines.data;
        st->key_text = f->text.data;
        st->key_count = f->lines.count;
        st->key_split = o->split;
        st->key_tab = tab;
    }

    ImGui::PushFont(g_fonts.mono, theme_mono_size());
    DiffGeom g = {};
    g.split = o->split;
    g.tab = tab;
    g.cw = ImGui::CalcTextSize("0").x;
    g.rh = floorf(ImGui::GetTextLineHeight() + ui_px(3));
    g.ty = floorf((g.rh - ImGui::GetTextLineHeight()) * 0.5f);
    g.pad = ui_px(5);
    g.num_w = floorf((f32)st->digits * g.cw + g.pad * 2.0f);
    g.sign_w = floorf(g.cw + ui_px(6));
    g.gutter_w = g.split ? g.num_w : g.num_w * 2.0f + g.sign_w;
    const f32 sb = ImGui::GetStyle().ScrollbarSize;
    const f32 total_h = (f32)st->rows.count * g.rh + g.rh;
    const f32 est_w = size.x - (total_h > size.y ? sb : 0.0f);
    const f32 est_side = g.split ? floorf((est_w - 1.0f) * 0.5f) : est_w;
    const f32 text_vis = est_side - g.gutter_w - g.pad;
    const f32 text_need = (f32)st->max_cols * g.cw + g.pad;
    const f32 content_w = est_w + (text_need > text_vis ? text_need - text_vis : 0.0f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_pal.card);
    ImGui::SetNextWindowContentSize(ImVec2(content_w, total_h));
    ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoNav);
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    g.x0 = win->InnerRect.Min.x;
    g.top = win->InnerRect.Min.y;
    g.vis_w = win->InnerRect.GetWidth();
    g.vis_h = win->InnerRect.GetHeight();
    g.side_w = g.split ? floorf((g.vis_w - 1.0f) * 0.5f) : g.vis_w;
    g.scroll_x = ImGui::GetScrollX();
    g.y0 = g.top - ImGui::GetScrollY();

    // One invisible button over the visible area takes the mouse (press / drag / release).
    ImGui::SetCursorScreenPos(win->InnerRect.Min);
    ImGui::InvisibleButton("##hit", ImVec2(fmaxf(g.vis_w, 1.0f), fmaxf(g.vis_h, 1.0f)));
    const bool hovered = ImGui::IsItemHovered(), activated = ImGui::IsItemActivated(), active = ImGui::IsItemActive();
    handle_mouse(o, st, g, hovered, activated, active);
    const bool focused = ImGui::IsWindowFocused();
    if ((focused || hovered) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) copy_text(f, st);
    if (focused && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) st->has_sel = false;
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        st->menu_row = st->hover_row;
        st->menu_side = st->hover_side;
        ImGui::OpenPopup("##dvctx");
    }
    if (ImGui::BeginPopup("##dvctx")) {
        const bool has_text = st->has_sel && !(st->sel_anchor_row == st->sel_caret_row && st->sel_anchor_col == st->sel_caret_col);
        if (ImGui::MenuItem(has_text ? "Copy" : "Copy line", "Ctrl+C", false, has_text || st->menu_row >= 0)) {
            const i32 hr = st->hover_row;
            const u8 hs = st->hover_side;
            st->hover_row = st->menu_row;
            st->hover_side = st->menu_side;
            copy_text(f, st);
            st->hover_row = hr;
            st->hover_side = hs;
        }
        if (o->context_menu) {
            ImGui::Separator();
            o->context_menu(o->user, st->menu_row >= 0 ? side_line(st, (u32)st->menu_row, st->menu_side) : DIFF_VIEW_NONE);
        }
        ImGui::EndPopup();
    }
    ImGui::SetCursorPos(ImVec2(0, 0));
    ImGui::Dummy(ImVec2(content_w, total_h));

    // Visible rows only (100k-line diffs cost the same as small ones).
    const f32 sy = ImGui::GetScrollY();
    u32 first = (u32)fmaxf(0.0f, floorf(sy / g.rh));
    u32 last = (u32)fmaxf(0.0f, ceilf((sy + g.vis_h) / g.rh));
    if (last > st->rows.count) last = st->rows.count;
    if (first > last) first = last;
    const u8 sides = g.split ? 2 : 1;
    for (u32 r = first; r < last; ++r) {
        const f32 y = g.y0 + (f32)r * g.rh;
        const u32 line = st->rows.data[r].left != DIFF_VIEW_NONE ? st->rows.data[r].left : st->rows.data[r].right;
        if (kind_of(f, line) == DL_HUNK) {
            draw_hunk_row(dl, o, st, g, r, y);
            continue;
        }
        for (u8 s = 0; s < sides; ++s) draw_row_side(dl, o, st, g, r, s, y);
    }
    for (u8 s = 0; s < sides; ++s) {
        const f32 gx = side_x(g, s) + g.gutter_w;
        dl->AddRectFilled(ImVec2(gx - 1.0f, g.top), ImVec2(gx, g.top + g.vis_h), g_diffc.gutter_line);
    }
    if (g.split) dl->AddRectFilled(ImVec2(g.x0 + g.side_w, g.top), ImVec2(g.x0 + g.side_w + 1.0f, g.top + g.vis_h), g_diffc.gutter_line);

    const u32 from = (u32)fmaxf(0.0f, floorf(g.scroll_x / g.cw));
    const u32 to = from + (u32)(g.side_w / g.cw) + 2;
    for (u8 s = 0; s < sides; ++s) {
        const f32 tx0 = side_x(g, s) + g.gutter_w;
        // Hunk headers span both sides in split mode: the left side's clip rect covers the full width for them.
        for (int pass = 0; pass < 2; ++pass) {
            const bool hunks = pass == 1;
            if (hunks && s) break;
            const f32 clip_r = hunks ? g.x0 + g.vis_w : side_x(g, s) + g.side_w;
            dl->PushClipRect(ImVec2(tx0, g.top), ImVec2(clip_r, g.top + g.vis_h), true);
            for (u32 r = first; r < last; ++r) {
                const u32 line = side_line(st, r, s);
                const bool is_hunk = line != DIFF_VIEW_NONE && kind_of(f, line) == DL_HUNK;
                if (is_hunk != hunks) continue;
                draw_row_text(dl, o, st, g, r, s, g.y0 + (f32)r * g.rh, from, hunks ? from + (u32)(g.vis_w / g.cw) + 2 : to);
            }
            dl->PopClipRect();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
}

bool diff_view_busy() {
    const bool d = s_dragging;
    s_dragging = false;
    return d;
}

// ---- header ---------------------------------------------------------------------------------------------------

f32 diff_view_header_height() { return theme_header_height(); }

u8 diff_view_header(const char* path, const char* old_path, u8 badge, u32 added, u32 removed) {
    u8 changed = 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, h = diff_view_header_height(), pad = theme_section_pad(), gap = theme_gap();
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.025f));
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(ImGuiCol_Border));

    // Right side, right to left: whitespace toggle, unified / split switch, stats.
    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 fh = ImGui::GetFrameHeight(), cy = floorf(a.y + (h - fh) * 0.5f);
    const char* modes[] = { "Unified", "Split" };
    const f32 ws_w = theme_tool_button_width("Hide whitespace");
    const f32 seg_w = floorf(theme_tool_button_width(modes[0])) + floorf(theme_tool_button_width(modes[1]));
    f32 x = a.x + w - pad - ws_w;
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    bool ws = g_settings.diff_hide_whitespace;
    if (theme_tool_toggle("Hide whitespace", &ws)) {
        g_settings.diff_hide_whitespace = ws;
        settings_dirty();
        changed |= DVH_WHITESPACE;
    }
    x -= seg_w + gap;
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    u32 mode = g_settings.diff_split ? 1 : 0;
    if (theme_segmented("##diffmode", modes, 2, &mode)) {
        g_settings.diff_split = mode == 1;
        settings_dirty();
        changed |= DVH_SPLIT;
    }
    (void)st;
    char plus[16], minus[16];
    snprintf(plus, sizeof(plus), "+%u", added);
    snprintf(minus, sizeof(minus), "\xE2\x88\x92%u", removed);
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 pw = ImGui::CalcTextSize(plus).x, mw = ImGui::CalcTextSize(minus).x;
    const f32 ty = floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
    if (added || removed) {
        x -= gap * 1.5f + mw;
        dl->AddText(ImVec2(x, ty), ui_col(g_pal.error), minus);
        x -= ui_px(6) + pw;
        dl->AddText(ImVec2(x, ty), ui_col(g_pal.ok), plus);
    }
    ImGui::PopFont();

    // Left: badge + path (renames: old -> new).
    const f32 bs = ui_px(12);
    ui_status_badge(dl, ImVec2(a.x + pad, floorf(a.y + (h - bs) * 0.5f)), bs, badge);
    const f32 px = a.x + pad + bs + gap, max_w = x - gap * 2.0f - px;
    const ImU32 dim = ui_col(g_pal.on_surface_variant), bright = ui_col(g_pal.on_surface);
    if (old_path && old_path[0] && strcmp(old_path, path) != 0) {
        const f32 arrow_w = ImGui::CalcTextSize("  \xE2\x86\x92  ").x;
        const f32 half = floorf((max_w - arrow_w) * 0.5f);
        const f32 ow = ui_path_text(dl, ImVec2(px, ty), half, old_path, dim, dim);
        dl->AddText(ImVec2(px + ow, ty), dim, "  \xE2\x86\x92  ");
        ui_path_text(dl, ImVec2(px + ow + arrow_w, ty), max_w - ow - arrow_w, path, dim, bright);
    } else {
        ui_path_text(dl, ImVec2(px, ty), max_w, path ? path : "", dim, bright);
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(w, 0.0f));
    return changed;
}
