#pragma once
// Icons of the toolbar row, the navigation pane and the status bar that widgets.h's ui_icon doesn't have. icon_draw
// takes both sets (values below ICON_COUNT go to ui_icon).
#include "app/widgets.h"

enum IconExtra : u8 {
    ICONX_TAG = 100, ICONX_REMOTE, ICONX_STASH, ICONX_POP, ICONX_TERMINAL, ICONX_EDITOR, ICONX_MERGE, ICONX_REBASE,
    ICONX_PR, ICONX_USER, ICONX_FETCH, ICONX_CANCEL,
};
// Vector icon centered on `c`, `size` tall.
void icon_draw(ImDrawList* dl, u8 icon, ImVec2 c, f32 size, ImU32 col);
