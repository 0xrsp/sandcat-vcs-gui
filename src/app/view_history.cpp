// History tab: commit list, commit details + diff (Phase 2 G owns this file).
#include "app/views.h"
#include "app/widgets.h"

void history_sidebar() {
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText(ImVec2(a.x + ui_px(12), a.y + ui_px(12)), ui_col(g_pal.on_surface_variant), "History comes in Phase 2.");
}

void history_content() { ui_empty_state(ICON_COMMIT, "No commit selected", "Select a commit to see its changes.", nullptr, 0); }
