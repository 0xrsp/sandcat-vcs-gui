#pragma once
// GUI settings in one ini file together with ImGui's own window state: a custom ImGui settings handler adds
// [LwGh][Settings] (theme, tools, view options, window placement) and [LwGh][Repos] (the repository list).
// File: lw-gh-gui.ini next to the exe when that file exists and passes zc/filetrust.h (portable), else
// %APPDATA%\lw-gh-gui\lw-gh-gui.ini.
// Dev runs (--ini <path>) use that file; --no-ini uses none, so scripted tests never touch the user's settings.
#include "zc/types.h"

constexpr u32 REPOS_MAX = 512;

struct RepoEntry {
    char path[1024];            // UTF-8 working directory
    char alias[128];            // display name override ("" = folder name / owner/name)
};

struct Settings {
    char theme[32];             // theme id ("system", "dark", ...)
    f32 zoom;
    bool has_placement;         // main window: normal rect (workspace coordinates) + maximized
    i32 x, y, w, h;
    bool maximized;
    // Tools
    char git_path[1024];        // "" = git on PATH
    char gh_path[1024];         // "" = gh on PATH
    char editor_cmd[1024];      // external editor command line, "{path}" replaced ("" = VS Code if found, else shell open)
    char shell_cmd[1024];       // terminal command line, run in the repo dir ("" = Windows Terminal, else cmd)
    // View
    f32 sidebar_width;          // middle pane (Changes / History lists), unscaled pixels
    f32 nav_width;              // left navigation pane, unscaled pixels
    u32 nav_collapsed;          // navigation sections collapsed: bit = NavSection (nav.h)
    f32 nav_split;              // repositories panel's share of the navigation column height (0.05 .. 0.95)
    bool diff_split;            // side-by-side instead of unified
    bool diff_hide_whitespace;  // -w
    u32 diff_tab_size;
    bool confirm_discard;       // ask before discarding changes
    bool confirm_force_push;
    u32 auto_fetch_minutes;     // background fetch interval, 0 = off
    bool check_updates;         // check for updates on startup (libextupdate)
    char update_skip_tag[64];   // release tag the user chose to skip ("" = none)
    // Repositories
    RepoEntry repos[REPOS_MAX];
    u32 repo_count;
    i32 selected_repo;          // index into repos, -1 = none
    char clone_dir[1024];       // default parent folder for clones / new repositories
};
extern Settings g_settings;

// After ImGui::CreateContext: registers the handler and loads the file. `path` overrides the location (dev);
// `disabled` = no file at all. Sets io.IniFilename so ImGui saves state + settings (periodically and on exit).
void settings_init(const wchar_t* path, bool disabled);
const char* settings_path();                // UTF-8, empty when disabled
const char* settings_ignored_why();         // why the portable ini next to the exe was refused ("" = it wasn't)
i32 settings_add_repo(const char* path8);   // returns its index (existing entry if the path is already listed)
void settings_remove_repo(u32 index);
void settings_dirty();                      // something in g_settings changed: save soon
void settings_save();                       // write now (on exit, before ImGui shuts down)
