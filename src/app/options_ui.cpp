// Options dialog (File > Options, Ctrl+,): integrations, git / gh, appearance, diffs, prompts, advanced. Edits
// g_settings live (saved with the ini).
#include "app/app.h"
#include "app/external.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include "gh/gh.h"
#include "git/git.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool s_open;
static u32 s_page;

void options_open() { s_open = true; }

static void hint_text(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, g_pal.on_surface_variant);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

static void label(const char* text) {
    ImGui::PushFont(g_fonts.medium, 0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

static void section_gap() { ImGui::Dummy(ImVec2(0.0f, ui_px(10))); }

// Status line of a detected tool: check + version + path, or the error.
static void tool_status(bool ok, const u32 v[3], const char* exe, const char* error) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const f32 is = ui_px(14), lh = ImGui::GetTextLineHeight();
    ui_icon(dl, ok ? ICON_CHECK : ICON_ERROR, ImVec2(floorf(p.x + is * 0.5f), floorf(p.y + lh * 0.5f)), is, ui_col(ok ? g_pal.ok : g_pal.error));
    ImGui::SetCursorScreenPos(ImVec2(p.x + is + ui_px(8), p.y));
    ImGui::PushTextWrapPos(0.0f);
    if (ok) ImGui::Text("Version %u.%u.%u  -  %s", v[0], v[1], v[2], exe);
    else ImGui::TextColored(g_pal.error, "%s", error[0] ? error : "Not found");
    ImGui::PopTextWrapPos();
}

static void picked_git(void*, const char* path) {
    if (!path) return;
    strncpy_s(g_settings.git_path, path, _TRUNCATE);
    settings_dirty();
    git_env_init(g_settings.git_path);
}
static void picked_gh(void*, const char* path) {
    if (!path) return;
    strncpy_s(g_settings.gh_path, path, _TRUNCATE);
    settings_dirty();
    gh_env_init(g_settings.gh_path);
}
static void picked_clone_dir(void*, const char* path) {
    if (!path) return;
    strncpy_s(g_settings.clone_dir, path, _TRUNCATE);
    settings_dirty();
}

// Text field + "Browse..." button on one row. True when the text was edited (and the field left).
static bool path_field(const char* id, const char* hint, char* buf, u32 cap, bool* browse) {
    ImGui::PushID(id);
    const f32 bw = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x);
    ImGui::InputTextWithHint("##path", hint, buf, cap);
    const bool edited = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();
    *browse = ImGui::Button("Browse...");
    ImGui::PopID();
    return edited;
}

static void page_integrations() {
    char desc[1200];
    label("External editor");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##editor", "Default: Visual Studio Code if installed, else the file's program", g_settings.editor_cmd,
                                 sizeof(g_settings.editor_cmd)))
        settings_dirty();
    ext_editor_describe(desc, sizeof(desc));
    char line[1300];
    snprintf(line, sizeof(line), "Opens with: %s", desc);
    hint_text(line);
    section_gap();
    label("Shell");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##shell", "Default: Windows Terminal if installed, else Command Prompt", g_settings.shell_cmd,
                                 sizeof(g_settings.shell_cmd)))
        settings_dirty();
    ext_shell_describe(desc, sizeof(desc));
    snprintf(line, sizeof(line), "Opens with: %s", desc);
    hint_text(line);
    section_gap();
    hint_text("Command lines are split into arguments; {path} is replaced by the file or folder (the editor gets it "
              "appended when the command doesn't mention it). Example: \"C:\\Tools\\nvim-qt.exe\" {path}");
}

static void page_git() {
    bool browse = false;
    label("Git");
    if (path_field("git", "git.exe on PATH", g_settings.git_path, sizeof(g_settings.git_path), &browse)) {
        settings_dirty();
        git_env_init(g_settings.git_path);
    }
    if (browse) app_pick_file("Choose git.exe", g_settings.git_path, "Programs", "*.exe", picked_git, nullptr);
    tool_status(g_git.ok, g_git.version, g_git.exe, g_git.error);
    section_gap();
    label("GitHub CLI");
    if (path_field("gh", "gh.exe on PATH", g_settings.gh_path, sizeof(g_settings.gh_path), &browse)) {
        settings_dirty();
        gh_env_init(g_settings.gh_path);
    }
    if (browse) app_pick_file("Choose gh.exe", g_settings.gh_path, "Programs", "*.exe", picked_gh, nullptr);
    tool_status(g_gh.ok, g_gh.version, g_gh.exe, g_gh.error);
    section_gap();
    hint_text("Leave a path empty to use the program found on PATH. GitHub sign-in is handled by the GitHub CLI "
              "(gh auth login); this app never stores a token.");
}

static void page_appearance() {
    label("Theme");
    const f32 avail = ImGui::GetContentRegionAvail().x, gap = ui_px(8);
    const f32 tile_w = floorf((avail - gap) * 0.5f), tile_h = floorf(ImGui::GetTextLineHeight() + ui_px(16));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (u32 i = 0; i < theme_count(); ++i) {
        if (i & 1) ImGui::SameLine(0.0f, gap);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)i);
        const bool clicked = ImGui::InvisibleButton("##theme", ImVec2(tile_w, tile_h));
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = theme_mode() == (ThemeMode)i;
        const ImVec2 b(a.x + tile_w, a.y + tile_h);
        if (on || hov) dl->AddRectFilled(a, b, ui_col(on ? g_pal.secondary_container : theme_mix(g_pal.card, g_pal.on_surface, 0.05f)), ui_px(4));
        dl->AddRect(a, b, ui_col(on ? g_pal.secondary : g_pal.outline_variant), ui_px(4), 1.0f);
        const f32 sh = tile_h - ui_px(14);
        const f32 sw = theme_swatch(dl, ImVec2(a.x + ui_px(7), a.y + ui_px(7)), sh, (ThemeMode)i);
        dl->AddText(ImVec2(a.x + ui_px(7) + sw + ui_px(10), floorf(a.y + (tile_h - ImGui::GetTextLineHeight()) * 0.5f)),
                    ui_col(g_pal.on_surface), theme_name((ThemeMode)i));
        if (clicked) {
            theme_set_mode((ThemeMode)i);
            strncpy_s(g_settings.theme, theme_id((ThemeMode)i), _TRUNCATE);
            settings_dirty();
        }
    }
    section_gap();
    label("Zoom");
    if (ImGui::Button(" - ")) ui_zoom(-1);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%d %%", (int)roundf(g_settings.zoom * 100.0f));
    ImGui::SameLine();
    if (ImGui::Button(" + ")) ui_zoom(1);
    ImGui::SameLine();
    if (ImGui::Button("Reset")) cmd_zoom_reset();
}

static void page_diffs() {
    if (ImGui::Checkbox("Split view (side by side)", &g_settings.diff_split)) settings_dirty();
    if (ImGui::Checkbox("Hide whitespace changes", &g_settings.diff_hide_whitespace)) settings_dirty();
    section_gap();
    label("Tab size");
    int t = (int)g_settings.diff_tab_size;
    ImGui::SetNextItemWidth(theme_int_input_width(2));
    if (ImGui::InputInt("##tab", &t)) {
        g_settings.diff_tab_size = (u32)(t < 1 ? 1 : t > 16 ? 16 : t);
        settings_dirty();
    }
}

static void page_prompts() {
    hint_text("Ask before:");
    if (ImGui::Checkbox("Discarding changes", &g_settings.confirm_discard)) settings_dirty();
    if (ImGui::Checkbox("Force pushing", &g_settings.confirm_force_push)) settings_dirty();
}

static void page_advanced() {
    label("Background fetch");
    int m = (int)g_settings.auto_fetch_minutes;
    ImGui::SetNextItemWidth(theme_int_input_width(4));
    if (ImGui::InputInt("##fetch", &m, 5, 30)) {
        g_settings.auto_fetch_minutes = (u32)(m < 0 ? 0 : m > 24 * 60 ? 24 * 60 : m);
        settings_dirty();
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(g_settings.auto_fetch_minutes ? "minutes" : "minutes (off)");
    section_gap();
    label("Default folder for new and cloned repositories");
    bool browse = false;
    if (path_field("clone", "Folder", g_settings.clone_dir, sizeof(g_settings.clone_dir), &browse)) settings_dirty();
    if (browse) app_pick_folder("Default folder for repositories", g_settings.clone_dir, picked_clone_dir, nullptr);
    section_gap();
    char line[1200];
    snprintf(line, sizeof(line), "Settings file: %s", settings_path()[0] ? settings_path() : "(none: this run doesn't save settings)");
    hint_text(line);
}

void options_draw() {
    if (!ui_modal_begin("##options", "Options", &s_open, ui_px(760))) return;
    static const char* const pages[] = { "Integrations", "Git", "Appearance", "Diffs", "Prompts", "Advanced" };
    const f32 h = ui_px(400), nav_w = ui_px(160);
    ImGui::BeginChild("##nav", ImVec2(nav_w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 rh = floorf(ImGui::GetTextLineHeight() + ui_px(14));
    for (u32 i = 0; i < ARRAY_COUNT(pages); ++i) {
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##page", ImVec2(nav_w - ui_px(8), rh))) s_page = i;
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = s_page == i;
        if (on || hov) dl->AddRectFilled(a, ImVec2(a.x + nav_w - ui_px(8), a.y + rh), ui_col(on ? g_pal.secondary_container : theme_mix(g_pal.card, g_pal.on_surface, 0.05f)), ui_px(4));
        if (on) dl->AddRectFilled(ImVec2(a.x, a.y + ui_px(6)), ImVec2(a.x + ui_px(3), a.y + rh - ui_px(6)), ui_col(g_pal.primary), ui_px(2));
        ImGui::PushFont(on ? g_fonts.medium : g_fonts.regular, 0.0f);
        dl->AddText(ImVec2(a.x + ui_px(12), floorf(a.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(on ? g_pal.on_surface : g_pal.on_surface_variant), pages[i]);
        ImGui::PopFont();
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, ui_px(16));
    ImGui::BeginChild("##page", ImVec2(0.0f, h));
    switch (s_page) {
        case 0: page_integrations(); break;
        case 1: page_git(); break;
        case 2: page_appearance(); break;
        case 3: page_diffs(); break;
        case 4: page_prompts(); break;
        default: page_advanced(); break;
    }
    ImGui::EndChild();
    static const char* const buttons[] = { "Close" };
    ui_modal_buttons(buttons, 1, 0, 0);
    ui_modal_end();
}
