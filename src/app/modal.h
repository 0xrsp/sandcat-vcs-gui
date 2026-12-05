#pragma once
// Modal dialogs: a centered ImGui popup modal with a title row (+ close x), the caller's body, and a right-aligned
// button row (Enter = default button, Esc = cancel). And the error dialog every failed task ends in.
//
//     if (ui_modal_begin("##confirm", "Discard changes?", &s_open, ui_px(440))) {
//         ImGui::TextWrapped("...");
//         static const char* const buttons[] = { "Cancel", "Discard" };
//         if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) discard();
//         ui_modal_end();
//     }
#include "core/types.h"

// Opens the popup while *open is set (and closes it when the caller clears *open). True while visible: draw the
// body, the buttons, then ui_modal_end. The x button and Esc clear *open.
bool ui_modal_begin(const char* id, const char* title, bool* open, f32 width);
// Right-aligned buttons, left to right. `default_btn` is filled (red when `danger`) and pressed by Enter (when
// `default_enabled`); `cancel_btn` is pressed by Esc (-1: Esc just closes). Pressing any button closes the dialog
// unless its bit is set in `keep_open_mask`. Returns the pressed button or -1.
i32 ui_modal_buttons(const char* const* labels, u32 count, i32 default_btn, i32 cancel_btn, bool default_enabled = true,
                     bool danger = false, u32 keep_open_mask = 0);
void ui_modal_end();

// One-call form: body callback + buttons.
struct UiModal {
    const char* title;
    f32 width;                      // 100 % pixels (0 = 460)
    void (*body)(void* user);
    void* user;
    const char* const* buttons;
    u32 button_count;
    i32 default_btn, cancel_btn;
    bool default_enabled;
    bool danger;
};
i32 ui_modal(const char* id, bool* open, const UiModal* m);

// Dialogs that act on the open repository remember it when they open; a background task (clone / create finished,
// folders dropped) may switch repositories while one is open. Before drawing such a dialog each frame, ui_repo_keep
// closes it (clears *open, false) when another repository (or none) is open now, so its operation (with names / shas
// of the old repository) never runs on the new one. Repository switches happen between frames (repo_poll), so a
// button pressed in a frame that passed the check acts on the bound repository.
struct UiRepoBind {
    char path[1024];            // repo_path() at bind time ("" none)
};
void ui_repo_bind(UiRepoBind* b);                       // the repository open now
void ui_repo_bind_path(UiRepoBind* b, const char* path);    // a given one (a task's repository)
bool ui_repo_bound(const UiRepoBind* b);                // that repository is still the open one
bool ui_repo_keep(const UiRepoBind* b, bool* open);     // ui_repo_bound, else *open = false

// Error dialog: title, the failing command (optional, e.g. "git push origin main") and git's / gh's message in a
// scrollable, selectable monospace box with a Copy button. Queues up to 4; shown one after the other.
void ui_error_show(const char* title, const char* message, const char* command);
void ui_errors_draw();              // once per frame (ui.cpp)
bool ui_errors_pending();
