// Toolbar: current repository / current branch dropdowns and the sync button (Phase 2 H owns this file).
#include "app/app.h"
#include "app/filter_list.h"
#include "app/settings.h"
#include "app/views.h"
#include "app/widgets.h"
#include <string.h>

static FilterListState s_repo_list;
static bool s_open_repo_list;

static void repo_item(void*, u32 i, FilterListItem* out) {
    const RepoEntry& r = g_settings.repos[i];
    const char* slash = strrchr(r.path, '\\');
    const char* fslash = strrchr(r.path, '/');
    if (fslash > slash) slash = fslash;
    out->label = r.alias[0] ? r.alias : slash ? slash + 1 : r.path;
    out->detail = nullptr;
    out->section = 0;
    out->icon = ICON_REPO;
    out->current = (i32)i == g_settings.selected_repo;
}

void toolbar_repo_button(ImVec2 size) {
    const char* name = app_repo_name();
    const bool open = ImGui::IsPopupOpen("##repo_picker");
    UiToolbarButton b = { "repo", "Current repository", name ? name : "No repository", ICON_REPO, true, open, false, -1.0f };
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if (ui_toolbar_button(&b, size) || s_open_repo_list) {
        s_open_repo_list = false;
        filter_list_reset(&s_repo_list);
        ImGui::OpenPopup("##repo_picker");
    }
    if (filter_list_begin_popup("##repo_picker", ImVec2(a.x, a.y + size.y))) {
        static const char* const sections[] = { "Repositories" };
        const FilterListDesc d = { g_settings.repo_count, repo_item, nullptr, sections, 1, "Filter repositories",
                                   "No repositories yet: add one with Ctrl+O.", 0.0f };
        const i32 pick = filter_list_draw("##repos", &s_repo_list, &d, ui_px(380));
        if (pick >= 0) {
            g_settings.selected_repo = pick;
            settings_dirty();
            ImGui::CloseCurrentPopup();
        }
        filter_list_end_popup();
    }
}

void toolbar_branch_button(ImVec2 size) {
    UiToolbarButton b = { "branch", "Current branch", "-", ICON_BRANCH, true, false, !app_has_repo(), -1.0f };
    if (ui_toolbar_button(&b, size)) app_todo("The branch list");
}

void toolbar_sync_button(ImVec2 size) {
    UiToolbarButton b = { "sync", "Last fetched: never", "Fetch origin", ICON_SYNC, false, false, !app_has_repo(), -1.0f };
    if (ui_toolbar_button(&b, size)) cmd_fetch();
}

void cmd_show_repo_list() { s_open_repo_list = true; }
void cmd_show_branch_list() { app_todo("The branch list"); }
void cmd_push() { app_todo("Push"); }
void cmd_pull() { app_todo("Pull"); }
void cmd_fetch() { app_todo("Fetch"); }
