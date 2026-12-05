#pragma once
// The window chrome around the panes (docs/DESIGN.md §6.6): the toolbar row (actionbar.cpp) and the status bar
// (statusbar.cpp). Both draw from plain state structs, so the demo (demo.cpp) shows the same widgets with sample data;
// the real ones fill them from the repository snapshot and run the commands.
#include "zc/types.h"
#include "imgui.h"

// ---- toolbar row ----
enum AbAction : u8 {
    AB_NONE, AB_FETCH, AB_PULL, AB_PUSH, AB_FORCE_PUSH, AB_NEW_BRANCH, AB_MERGE, AB_REBASE, AB_STASH, AB_POP, AB_TERMINAL,
    AB_EXPLORER, AB_EDITOR, AB_PR, AB_CANCEL, AB_COUNT
};
enum AbPushKind : u8 { AB_PUSH_PUSH, AB_PUSH_PUBLISH_BRANCH, AB_PUSH_PUBLISH_REPO };

struct AbState {
    bool enabled[AB_COUNT];     // per AbAction
    u8 push_kind;               // AbPushKind: the Push button's label / icon
    u32 ahead, behind;          // counts on Push / Pull (0 = none shown)
    bool diverged;              // a small ▾ next to Push offers force push (also on right-click)
    const char* remote;         // tooltips ("origin")
    u64 pr_number;              // open pull request of the branch (0 = "Pull request" creates one)
    bool busy;                  // a sync runs: progress strip + cancel
    f32 fraction;               // < 0 = indeterminate
    const char* busy_text;      // tooltip of the strip / cancel
    // Right-aligned chips (CI checks, account): draws them ending at the cursor's x + width (measure = only the
    // width); returns their width. May be null.
    f32 (*chips)(f32 h, bool measure);
};
// A flat segment at the cursor (CI checks, account), like the status bar's: icon (or `avatar`, a round picture) + text,
// `h` tall, a background only while hovered / pressed / its popup is `open`; true when clicked. dev label = text.
f32 chrome_chip_width(const char* text, bool avatar = false);
bool chrome_chip(const char* id, u8 icon, ImU32 icon_col, const char* text, ImU32 text_col, f32 h, bool open,
                 ImTextureID avatar = ImTextureID_Invalid);
u32 chrome_avatar_px();                 // the avatar's drawn size in pixels
void chrome_chip_divider(f32 h);        // a 1 px separator at the cursor's x, `h` tall (between chips)
// The CI checks popover (popup "##checks_pop", opened by the chip), top-right corner at `pos` (github_ui.cpp). True
// when Refresh was clicked.
struct GhChecks;
bool github_checks_popover(ImVec2 pos, const GhChecks* checks, const char* error, bool loading);

f32 actionbar_height();
// The row at the cursor, `size` wide (its height = actionbar_height). Returns the action clicked this frame.
u8 actionbar_draw(const AbState* st, ImVec2 size);
void actionbar_real(ImVec2 size);           // ViewTable.actionbar: state from the snapshot, runs the commands
void actionbar_force_menu_open();           // dev: the force push menu (--open sync-menu)

// ---- status bar ----
struct SbState {
    const char* path;           // repository path (click: Explorer); null = no repository
    const char* branch;         // "main" / "detached at abc1234" / "no commits yet"
    const char* upstream;       // "origin/main" ("" = none)
    u32 ahead, behind;
    bool has_ab;
    const char* fetched;        // "fetched 5 minutes ago" ("" = no remote)
    const char* op;             // "MERGING" / "REBASING 2/5" ("" = none)
    const char* task;           // the running task ("" = none)
    f32 task_fraction;          // < 0 = indeterminate
    u32 task_more;              // other running tasks
    const char* git;            // "git 2.56.1" / "git missing"
    bool git_bad;
    const char* gh;             // "gh: login@github.com" / "gh: not signed in" / "gh missing"
    bool gh_bad;
};
enum SbClick : u8 { SB_NONE, SB_PATH, SB_BRANCH, SB_GH, SB_GIT, SB_TASK };
f32 statusbar_height();
u8 statusbar_draw(const SbState* st, ImVec2 size);
void statusbar_real(ImVec2 size);           // ViewTable.statusbar
