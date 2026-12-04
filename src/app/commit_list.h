#pragma once
// Virtualized commit list (History / compare sidebars): one line per commit - subject with small tag / branch badges
// after it, then right-aligned dim author and compact relative time ("3d"), and a small "unpushed" arrow at the right
// edge. Selection with the mouse
// and Up / Down / PageUp / PageDown / Home / End, a context menu hook, and a "near the end" signal for paged loading.
// Rows come from a callback (only visible rows are asked), so the caller's paged tables are read in place.
#include "git/log.h"
#include "imgui.h"

struct CommitListItem {
    const GitLog* log;          // the commit's page (strings, decorations)
    const GitCommit* commit;
    bool unpushed;
};

typedef void (*CommitListGetFn)(void* user, u32 index, CommitListItem* out);
typedef void (*CommitListMenuFn)(void* user, u32 index);   // body of the row's context menu (inside BeginPopup)

struct CommitListDesc {
    u32 count;
    CommitListGetFn get;
    CommitListMenuFn context_menu;  // null = none
    void* user;
    const char* empty_text;         // shown when count == 0 (null = nothing)
    bool loading_more;              // a page is loading: a "Loading..." row after the last one
    const char* highlight;          // filter text to tint in subjects (case-insensitive), null / "" = none
};

struct CommitListState {            // caller-owned, one per list
    i32 selected;                   // row, -1 = none
    bool scroll_to_selected;        // set by the caller after changing `selected`
    bool take_focus;                // set by the caller: the list takes the keyboard focus next frame
    bool focused;                   // had the keyboard focus last frame
    f32 scroll_rows;                // set by the caller: scroll by this many rows next frame (rows inserted above)
    bool scroll_top;                // set by the caller: scroll to the top next frame
    i32 menu_row;                   // row of the open context menu
    i32 open_menu;                  // set by the caller: open the context menu of this row next frame (-1 / 0 = none)
    bool open_menu_set;             // ... when this is true
    f32 scroll_y;                   // last scroll offset (read-only)
    u32 first_visible, last_visible;    // last frame's visible rows (read-only)
};

struct CommitListResult {
    bool selection_changed;
    bool near_end;                  // the visible rows reach the last ~2 screens: load the next page
    bool up_from_top;               // Up pressed on the first row (move the focus to a filter above)
};

f32 commit_list_row_height();
// "2026-12-01 14:03" in local time.
const char* commit_list_date(i64 unix_seconds, char* buf, u32 cap);
// The decoration badges of a commit (tags, local / remote branches; HEAD itself and "<remote>/HEAD" skipped), right
// to left ending at `right`, at most `max_w` wide (then "+N"). Returns the width used (0 = none); dl == null only
// measures.
f32 commit_list_badges(ImDrawList* dl, const GitLog* log, const GitCommit* c, f32 right, f32 cy, f32 max_w);
CommitListResult commit_list_draw(const char* id, const CommitListDesc* d, CommitListState* st, ImVec2 size);
