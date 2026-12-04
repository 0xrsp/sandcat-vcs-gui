#pragma once
// The fixed GitHub-Desktop-like window layout (docs/DESIGN.md §6.6): toolbar row (repository / branch / sync
// buttons + right area), banner strip, left sidebar with Changes / History tabs and a draggable splitter, content.
// The regions are filled through a table of view functions: g_views (views.h, the real views) or the demo's.
#include "core/types.h"
#include "imgui.h"

struct ViewTable {
    void (*toolbar_repo)(ImVec2 size);
    void (*toolbar_branch)(ImVec2 size);
    void (*toolbar_sync)(ImVec2 size);
    void (*toolbar_right)(ImVec2 size);
    void (*banners)();
    void (*welcome)();                      // no repository: the whole body
    bool (*unavailable)();                  // the selected repository can't be opened ...
    void (*unavailable_view)();             // ... the whole body then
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
    void (*dialogs)();                      // after the layout, once per frame
};
extern const ViewTable g_views;

void layout_draw(const ViewTable* v);       // below the main menu bar, the whole viewport
f32 layout_toolbar_height();
