#pragma once
// The window contents (docs/DESIGN.md §6.5). main_gui.cpp owns the Win32 window, D3D11 and the frame loop and calls
// these once per frame; everything drawn lives behind this interface.
#include "zc/types.h"

void ui_init(void* hwnd);           // after ImGui + fonts are set up
void ui_shutdown();
// Between frames: adopt finished background work (repository snapshots, task results). True when something changed.
bool ui_poll();
void ui_draw(bool* quit);           // inside ImGui::NewFrame / Render
bool ui_busy();                     // background work running: keep redrawing ~10x per second for progress
const char* ui_title();             // window title suffix (current repository), null = none
void ui_zoom(i32 dir);              // Ctrl+Wheel
enum ThemeMode : u8;
void ui_set_theme(ThemeMode t);     // View > Theme / Options: apply and save in the settings
void ui_app_activated();            // the window got focus back: refresh the current repository's status
void ui_files_dropped(const char* const* paths, u32 count);     // folders dropped on the window: add repositories
// Dev / test hooks (main_gui.cpp flags): a PNG of the window is taken by the shell when ui_take_shot returns a path.
const wchar_t* ui_take_shot();

// Dev flags, before ui_init: --demo (sample data through the real widgets), --demo-dialog <name> (open a dialog:
// options, error, confirm, todo, shortcuts, about, repo-list), --split (split diffs for this run).
struct UiDevFlags {
    bool demo;
    bool scripted;
    char demo_dialog[32];
    bool split;
    char view[256];             // --view <steps>: History tab dev hooks (history_dev_view)
    char open[1100];                // --open <name>: a real dialog once the repository is ready (views.h views_dev_open)
};
void ui_dev_flags(const UiDevFlags* f);

// Modal OS dialogs run outside the ImGui frame: main_gui.cpp takes a queued request after Present, runs the folder /
// file picker and hands the result back (null = cancelled).
struct UiOsDialog {
    bool folder;                // folder picker, else "open file"
    char title[384];            // UTF-8
    char initial[PATH_CAP];     // initial folder / file
    char filter_name[192];      // file picker: "Programs"
    char filter_spec[192];      // file picker: "*.exe"
};
bool ui_take_os_dialog(UiOsDialog* out);
void ui_os_dialog_done(const char* path);       // UTF-8; null = cancelled
