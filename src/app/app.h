#pragma once
// App-wide UI state and services shared by the views (ui.cpp owns them).
#include "core/types.h"

enum AppTab : u8 { TAB_CHANGES, TAB_HISTORY };

struct AppState {
    u8 tab;                     // AppTab: sidebar tab
    bool demo;                  // --demo: fixed sample data through the real widgets (demo.cpp)
    bool find_requested;        // Ctrl+F: the active list focuses its filter (consumed by the view)
    bool focus_summary;         // Ctrl+G: the commit summary takes the focus (consumed by commit_box.cpp)
    bool show_shortcuts;        // Help > Keyboard shortcuts window
    bool show_about;
    bool quit;
};
extern AppState g_app;

// The selected repository (g_settings.repos[g_settings.selected_repo]): working directory and display name
// (alias, else the folder name); null when none is selected.
const char* app_repo_path();
const char* app_repo_name();
bool app_has_repo();            // a repository is selected (or the demo runs)

// Modal OS dialogs (folder / file pickers) can't run inside an ImGui frame: the request is queued and main_gui.cpp
// runs it after Present (ui_take_os_dialog), then `done` runs on the UI thread with the UTF-8 path, or null when
// cancelled. One at a time; a second request while one is queued is dropped (false).
typedef void (*AppPathFn)(void* user, const char* path);
bool app_pick_folder(const char* title, const char* initial, AppPathFn done, void* user);
bool app_pick_file(const char* title, const char* initial, const char* filter_name, const char* filter_spec, AppPathFn done,
                   void* user);

// Placeholder for commands that a later phase implements: an info dialog naming the feature.
void app_todo(const char* what);

// Runs an external launch (external.h) and shows its error, if any, in the error dialog.
void app_open_in_editor(const char* path);
void app_open_shell(const char* dir);
void app_show_in_explorer(const char* path);
void app_open_url(const char* url);
