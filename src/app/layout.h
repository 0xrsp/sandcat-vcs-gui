#pragma once
// The window layout (docs/DESIGN.md §6.6): one toolbar row (+ a sync progress strip), then three resizable panes -
// navigation (repositories, branches, remotes, tags, stashes) | Changes / History lists | content (banners on top) -
// and a status bar. The regions are filled through a table of view functions: g_views (views.h, the real views) or
// the demo's.
#include "core/types.h"
#include "imgui.h"

struct ViewTable {
    void (*actionbar)(ImVec2 size);         // toolbar row (chrome.h)
    void (*nav)();                          // left pane contents (nav.h)
    void (*statusbar)(ImVec2 size);
    void (*banners)();                      // slim strips at the top of the content pane
    void (*welcome)();                      // no repository: middle + content area
    bool (*unavailable)();                  // the selected repository can't be opened ...
    void (*unavailable_view)();             // ... middle + content area then
    u32 (*changes_count)();
    void (*changes_sidebar)();
    f32 (*commit_box_height)();
    void (*commit_box)();
    bool (*conflicts_active)();
    void (*conflicts_content)();
    void (*changes_content)();
    bool (*compare_active)();
    void (*compare_sidebar)();
    void (*compare_content)();
    void (*history_sidebar)();
    void (*history_content)();
    bool (*nav_content_active)();           // the navigation pane put something into the content pane (a stash)
    void (*nav_content)();
    void (*nav_content_close)();            // a click in the middle pane / a tab change returns to the tab's content
    void (*dialogs)();                      // after the layout, once per frame
};
extern const ViewTable g_views;

void layout_draw(const ViewTable* v);       // below the main menu bar, the whole viewport

// A compact empty state at the cursor: icon + title line, a wrapped hint, then a row of small buttons. Returns the
// clicked button or -1. Used where there is nothing to show (no repository, repository missing).
i32 layout_empty(u8 icon, const char* title, const char* text, const char* const* buttons, u32 count);
