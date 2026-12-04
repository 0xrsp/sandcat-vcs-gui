#pragma once
// Virtualized list of changed files (Changes sidebar, commit / stash file lists): optional tri-state checkbox per row
// and an "N changed files" header checkbox, dim directory + bright file name, status badge at the right, selection
// with the mouse and Up / Down / Home / End / PageUp / PageDown, Space toggles the selected row's checkbox, a context
// menu hook. Rows come from a callback, so the caller's flat tables are read in place (only visible rows are asked).
#include "core/types.h"
#include "imgui.h"

struct FileListItem {
    const char* path;           // repository-relative, '/' separators
    const char* old_path;       // renames / copies: the original path (tooltip), else null
    u8 badge;                   // BadgeKind (theme.h)
    u8 check;                   // CheckState (widgets.h); ignored without checkboxes
};

typedef void (*FileListGetFn)(void* user, u32 index, FileListItem* out);
typedef void (*FileListMenuFn)(void* user, u32 index);     // body of the row's context menu (inside BeginPopup)

// Multi-selection (optional, for bulk actions): rows are "marked" through the caller's callbacks, so the caller keeps
// the marks wherever it likes (by path across refreshes). Click marks only the clicked row, Ctrl+click toggles it,
// Shift+click / Shift+Up / Down mark the range from the anchor, Ctrl+A marks every row. Right-clicking an unmarked
// row marks only it, so a context menu always acts on the marked rows.
enum FileListMarkOp : u8 {
    FLM_ONLY,                       // clear every mark, then mark first..last
    FLM_TOGGLE,                     // toggle first
};
typedef bool (*FileListIsMarkedFn)(void* user, u32 index);
typedef void (*FileListMarkFn)(void* user, u8 op, u32 first, u32 last);    // FileListMarkOp; first <= last

struct FileListDesc {
    u32 count;
    FileListGetFn get;
    FileListMenuFn context_menu;    // null = no context menu
    void* user;
    bool checkboxes;
    bool header;                    // "N changed files" row with a tri-state checkbox (with checkboxes)
    u8 header_check;                // CheckState of the header
    const char* empty_text;         // shown when count == 0 (null = nothing)
    FileListIsMarkedFn is_marked;   // both set = multi-selection
    FileListMarkFn mark;
};

struct FileListState {              // caller-owned, one per list
    i32 selected;                   // row, -1 = none (the focused row; with multi-selection also marked)
    bool scroll_to_selected;        // set by the caller after changing `selected` itself
    bool focused;                   // the list had the keyboard focus last frame (selection drawn in the accent color)
    i32 menu_row;                   // row of the open context menu
    i32 anchor;                     // multi-selection: start of Shift ranges
};

struct FileListResult {
    bool selection_changed;
    i32 toggled;                    // row whose checkbox was clicked / Space, -1 = none
    bool header_toggled;
    i32 activated;                  // double-clicked / Enter row, -1 = none
};

f32 file_list_row_height();
FileListResult file_list_draw(const char* id, const FileListDesc* d, FileListState* st, ImVec2 size);
