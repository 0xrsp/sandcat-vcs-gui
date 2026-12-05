#pragma once
// Left navigation column (docs/DESIGN.md §6.6): two panels stacked with a draggable line between them, each with a
// header strip (title, count, "+"), its own filter and scrolling: REPOSITORIES on top, then BRANCHES & REFS with
// collapsible sections (branches, remotes, tags, stashes, worktrees) that have counts and a "+" in their header. The widget is
// generic: sections come from a table of callbacks (nav_sections.cpp: the real repository; demo.cpp: sample data), so
// the demo draws the same widget. Rows: click = select (repositories: open; stashes: show in the right pane),
// double-click / Enter = the section's main action (branches: switch), right-click = the section's context menu.
#include "zc/types.h"
#include "imgui.h"

// Values index the collapse bits saved in the settings: new sections go last.
enum NavSection : u8 { NAV_REPOS, NAV_BRANCHES, NAV_REMOTES, NAV_TAGS, NAV_STASHES, NAV_WORKTREES, NAV_SECTION_COUNT };

struct NavItem {
    const char* label;          // matched by the filter (case-insensitive substring)
    const char* detail;         // dim text at the right (may be null)
    const char* badge;          // small pill before the detail ("↑2 ↓1", "gone"; may be null)
    const char* key;            // stable identity for menus / dev actions ("origin/main"); null = label
    u8 icon;                    // nav_icon (icons.h)
    u8 depth;                   // 0, or 1 for the children of a group row
    bool current;               // bold + check mark (current repository / branch)
    bool group;                 // collapsible group (a remote); the depth-1 rows after it are its children
    bool dim;
    u8 tone;                    // NavTone of the badge
    const char* tip;            // hover tooltip (may be null: the label when it is cut)
};
enum NavTone : u8 { NAV_TONE_ACCENT, NAV_TONE_WARN, NAV_TONE_DIM };

struct NavSectionDesc {
    const char* title;          // "BRANCHES"
    u32 count;                  // rows before filtering / collapsing
    // want_detail: the row is drawn (detail / badge needed); false while only filtering.
    void (*item)(u32 row, NavItem* out, bool want_detail);
    void (*click)(u32 row);     // may be null
    void (*activate)(u32 row);  // double-click / Enter; may be null
    void (*menu)(u32 row);      // context menu body (inside BeginPopup); may be null
    const char* add_tip;        // "+" button tooltip; null = no button
    void (*add)();              // "+" pressed (may open its own popup: nav_add_popup)
    void (*add_popup)();        // body of the "+" popup when the button opens one (null = add() only)
    bool selected_only;         // click marks the row as selected (repositories / stashes follow the app state)
    i32 selected;               // row shown as selected (-1 none): stash shown, ...
    const char* empty_hint;     // a dim row when the section has no rows (null = none)
};

// The panels: the repositories one shows NAV_REPOS, the refs one the other sections.
enum NavPanel : u8 { NAV_PANEL_REPOS, NAV_PANEL_REFS, NAV_PANEL_COUNT };

// Draws the column into the current window region. `count` sections: 1 (no repository) = only the repositories
// panel. Collapse state: g_settings.nav_collapsed; panel split: g_settings.nav_split.
void nav_draw(const char* id, NavSectionDesc* sections, u32 count);
// Ctrl+T / Ctrl+B: focus the section's panel filter (refs: limited to that section), expand + scroll to it.
void nav_focus(u8 section);
u8 nav_scope();                 // the section the refs filter is limited to (NAV_SECTION_COUNT = all)
const char* nav_filter();       // the filter of the panel focused last
const char* nav_panel_filter(u8 panel);

// ---- real sections (nav_sections.cpp) ----
void nav_real();                            // ViewTable.nav
bool nav_content_active();                  // the right pane shows what the nav selected (a stash)
void nav_content();                         // ... drawn there
void nav_content_close();                   // back to the tab's content (clicks in the middle pane, tab changes)
i32 nav_stash_shown();                      // stash index shown in the right pane, -1 none (dev state)
void nav_pop_stash();                       // toolbar "Pop": our stash of this branch, else stash@{0}
bool nav_can_pop_stash();
void nav_dialogs();                         // its confirmations, once per frame

// ---- dev (dev_script_actions.cpp): rows by "section/key" ("branches/main", "remotes/origin/x", "stashes/0") ----
// key = NavItem.key or label (worktrees: the path as git prints it); section names: repos, branches, remotes, tags,
// stashes, worktrees. -1 when not listed.
bool nav_dev_find(const char* spec, u32* section, u32* row);
bool nav_dev_activate(const char* spec);    // double-click
bool nav_dev_click(const char* spec);
bool nav_dev_menu(const char* spec);        // opens its context menu (then click:<menu item>)
