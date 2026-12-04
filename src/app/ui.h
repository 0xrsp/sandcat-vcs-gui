#pragma once
// The window contents (docs/DESIGN.md §6.5). main_gui.cpp owns the Win32 window, D3D11 and the frame loop and calls
// these once per frame; everything drawn lives behind this interface.
#include "core/types.h"

void ui_init(void* hwnd);           // after ImGui + fonts are set up
void ui_shutdown();
// Between frames: adopt finished background work (repository snapshots, task results). True when something changed.
bool ui_poll();
void ui_draw(bool* quit);           // inside ImGui::NewFrame / Render
bool ui_busy();                     // background work running: keep redrawing ~10x per second for progress
const char* ui_title();             // window title suffix (current repository), null = none
void ui_zoom(i32 dir);              // Ctrl+Wheel
void ui_app_activated();            // the window got focus back: refresh the current repository's status
void ui_files_dropped(const wchar_t* const* paths, u32 count);     // folders dropped on the window: add repositories
// Dev / test hooks (main_gui.cpp flags): a PNG of the window is taken by the shell when ui_take_shot returns a path.
const wchar_t* ui_take_shot();
