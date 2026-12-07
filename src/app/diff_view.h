#pragma once
// Diff of one file (git/diff.h DiffFile) in unified or split (side-by-side) mode, virtualized for 100k-line diffs:
// old / new line numbers, added / removed backgrounds with changed-word emphasis of paired lines, tabs expanded
// (g_settings.diff_tab_size), CRLF and "no newline at end of file" markers, horizontal scrolling (gutters stay put),
// mouse text selection + Ctrl+C (the selection, else the hovered line), syntax colors by the file's language
// (libcodeedit ce_core; old / new sides lexed separately, lexer state reset at every hunk), and placeholders for binary /
// too large / empty / submodule diffs.
//
// Partial commits: when the caller says the diff is selectable, clicking the gutter of a +/- line toggles it, dragging
// over the gutter sets a range to the first line's new state, clicking a hunk header toggles the whole hunk. The
// selection itself is the caller's (git/patch.h DiffSelection), reached through the DiffViewSel callbacks.
#include "git/diff.h"
#include "ce/highlight.h"
#include "imgui.h"

struct DiffViewSel {
    bool (*is_selected)(void* user, u32 line);              // line = index into DiffFile.lines (DL_ADD / DL_DEL)
    void (*set_line)(void* user, u32 line, bool selected);  // called for DL_ADD / DL_DEL lines only
    void (*toggle_hunk)(void* user, u32 hunk);              // index into DiffFile.hunks: all selected -> none, else all
    void* user;
};

struct DiffViewOpts {
    const DiffFile* file;
    bool split;                     // side by side (g_settings.diff_split)
    bool selectable;                // gutter clicks select lines (Changes view)
    DiffViewSel sel;
    u32 tab_size;                   // 0 = g_settings.diff_tab_size
    void (*show_anyway)(void* user);    // too-large placeholder button (null = none)
    void* user;
    // Right-click menu: the view adds "Copy"; this adds the caller's items below it (inside BeginPopup). line = the
    // clicked line (index into DiffFile.lines), DIFF_VIEW_NONE when none. Null = only "Copy".
    void (*context_menu)(void* user, u32 line);
    // Binary diff of an image file (image_view.h): where its two versions come from. Null = the "binary" placeholder.
    const struct ImageDiffSrc* image;
};

constexpr u32 DIFF_VIEW_NONE = 0xFFFFFFFFu;

struct DiffViewRow {
    u32 left, right;                // line index per side (unified: both the same); DIFF_VIEW_NONE = empty side
};

// Per line, computed once per layout so drawing never rescans a long line (a multi-MB minified line).
struct DiffViewLineInfo {
    u32 cols;                       // display width, tabs expanded (without the CRLF '\r')
    u32 emph_c0, emph_c1;           // changed-word emphasis, columns [c0, c1); c0 == c1 = none
    u32 span0, span_n;              // syntax spans of the line: DiffViewState.spans[span0, span0 + span_n), line-relative bytes
    bool simple;                    // ASCII without tabs: column == byte
};

struct DiffViewState {              // caller-owned, one per diff view; diff_view_free when done
    // Layout cache, rebuilt when the file, mode or tab size changes.
    const void* key_file;
    const void* key_lines;
    const void* key_text;
    u32 key_count;
    bool key_split;
    u32 key_tab;
    Vec<DiffViewRow> rows;
    Vec<u32> partner;               // per line: the paired -/+ line (changed-word emphasis), DIFF_VIEW_NONE
    Vec<DiffViewLineInfo> info;     // per line (count 0 when it couldn't be allocated: computed on the spot)
    Vec<HlSpan> spans;              // syntax colors of all lines (libcodeedit ce/highlight.h), by language of the path
    u32 max_cols;                   // widest line, tabs expanded
    u32 digits;                     // line number width
    // Gutter drag (line selection).
    bool dragging, drag_value;
    u8 drag_side;
    u32 drag_anchor, drag_cur;      // rows
    // Text selection: (row, byte column) on one side.
    bool has_sel, selecting;
    u8 sel_side;
    u32 sel_anchor_row, sel_anchor_col, sel_caret_row, sel_caret_col;
    i32 hover_row;
    u8 hover_side;
    bool hover_gutter;
    // Context menu: the row / side it was opened on.
    i32 menu_row;
    u8 menu_side;
};

void diff_view_draw(const char* id, const DiffViewOpts* o, DiffViewState* st, ImVec2 size);
void diff_view_reset(DiffViewState* st);    // drop the selection + cache (another file is shown)
void diff_view_free(DiffViewState* st);
// A diff view was drag-selecting during the last frame (keep rendering for auto-scroll). Clears the flag.
bool diff_view_busy();

// The strip above a diff: status badge, path (renames: old -> new), +added / -removed, Unified / Split switch and
// "Hide whitespace". Edits g_settings; returns DiffHeaderChange bits (whitespace: the caller re-runs the diff).
enum DiffHeaderChange : u8 { DVH_SPLIT = 1, DVH_WHITESPACE = 2 };
u8 diff_view_header(const char* path, const char* old_path, u8 badge, u32 added, u32 removed);
f32 diff_view_header_height();
