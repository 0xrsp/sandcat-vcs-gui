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

struct FileListDesc {
    u32 count;
    FileListGetFn get;
    FileListMenuFn context_menu;    // null = no context menu
    void* user;
    bool checkboxes;
    bool header;                    // "N changed files" row with a tri-state checkbox (with checkboxes)
    u8 header_check;                // CheckState of the header
    const char* empty_text;         // shown when count == 0 (null = nothing)
};

struct FileListState {              // caller-owned, one per list
    i32 selected;                   // row, -1 = none
    bool scroll_to_selected;        // set by the caller after changing `selected` itself
    bool focused;                   // the list had the keyboard focus last frame (selection drawn in the accent color)
    i32 menu_row;                   // row of the open context menu
};

struct FileListResult {
    bool selection_changed;
    i32 toggled;                    // row whose checkbox was clicked / Space, -1 = none
    bool header_toggled;
    i32 activated;                  // double-clicked / Enter row, -1 = none
};

f32 file_list_row_height();
FileListResult file_list_draw(const char* id, const FileListDesc* d, FileListState* st, ImVec2 size);
