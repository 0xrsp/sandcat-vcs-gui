// Placeholder window contents until the Phase 1 GUI foundation replaces this file (docs/PLAN.md).
#include "app/ui.h"
#include "app/settings.h"
#include "app/theme.h"
#include "gh/gh.h"
#include "git/git.h"
#include "imgui.h"

void ui_init(void*) {
    git_env_init(g_settings.git_path);
    gh_env_init(g_settings.gh_path);
}

void ui_shutdown() {}
bool ui_poll() { return false; }
bool ui_busy() { return false; }
const char* ui_title() { return nullptr; }
void ui_zoom(i32) {}
void ui_app_activated() {}
void ui_files_dropped(const wchar_t* const*, u32) {}
const wchar_t* ui_take_shot() { return nullptr; }

void ui_draw(bool* quit) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.4f));
    ImGui::TextUnformatted("lw-gh-gui");
    ImGui::PopFont();
    if (g_git.ok) ImGui::Text("git %u.%u.%u  %s", g_git.version[0], g_git.version[1], g_git.version[2], g_git.exe);
    else ImGui::TextColored(g_pal.error, "%s", g_git.error);
    if (g_gh.ok) ImGui::Text("gh %u.%u.%u  %s", g_gh.version[0], g_gh.version[1], g_gh.version[2], g_gh.exe);
    else ImGui::TextColored(g_pal.error, "%s", g_gh.error);
    if (theme_button("Quit")) *quit = true;
    ImGui::End();
}
