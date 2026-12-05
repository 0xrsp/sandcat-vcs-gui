// The window contents: menu bar, the fixed layout (layout.cpp), dialogs, hotkeys, background task completion.
#include "app/ui.h"
#include "app/app.h"
#include "app/demo.h"
#include "app/diff_view.h"
#include "app/external.h"
#include "app/hotkeys.h"
#include "app/layout.h"
#include "app/modal.h"
#include "app/repo.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/theme.h"
#include "app/version.h"
#include "app/views.h"
#include "app/widgets.h"
#include "core/file.h"
#include "gh/gh.h"
#include "git/git.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

AppState g_app;
static UiDevFlags s_dev;
static bool s_todo_open;
static char s_todo_what[128];

// ---- OS dialogs ---------------------------------------------------------------------------------------

namespace {
struct OsDialogRequest {
    bool queued, running;
    UiOsDialog d;
    AppPathFn done;
    void* user;
};
}  // namespace
static OsDialogRequest s_os;

static bool queue_os_dialog(bool folder, const char* title, const char* initial, const char* fname, const char* fspec, AppPathFn done, void* user) {
    if (s_os.queued || s_os.running) return false;
    s_os = {};
    s_os.queued = true;
    s_os.d.folder = folder;
    wide_from_utf8(s_os.d.title, ARRAY_COUNT(s_os.d.title), title ? title : "");
    wide_from_utf8(s_os.d.initial, ARRAY_COUNT(s_os.d.initial), initial ? initial : "");
    wide_from_utf8(s_os.d.filter_name, ARRAY_COUNT(s_os.d.filter_name), fname ? fname : "");
    wide_from_utf8(s_os.d.filter_spec, ARRAY_COUNT(s_os.d.filter_spec), fspec ? fspec : "");
    s_os.done = done;
    s_os.user = user;
    return true;
}

bool app_pick_folder(const char* title, const char* initial, AppPathFn done, void* user) {
    return queue_os_dialog(true, title, initial, nullptr, nullptr, done, user);
}
bool app_pick_file(const char* title, const char* initial, const char* filter_name, const char* filter_spec, AppPathFn done, void* user) {
    return queue_os_dialog(false, title, initial, filter_name, filter_spec, done, user);
}

bool ui_take_os_dialog(UiOsDialog* out) {
    if (!s_os.queued) return false;
    s_os.queued = false;
    s_os.running = true;
    *out = s_os.d;
    return true;
}

void ui_os_dialog_done(const wchar_t* path) {
    if (!s_os.running) return;
    s_os.running = false;
    char p8[MAX_PATH * 3];
    const bool ok = path && utf8_from_wide(p8, sizeof(p8), path);
    if (s_os.done) s_os.done(s_os.user, ok ? p8 : nullptr);
}

// ---- repository + external launches -----------------------------------------------------------------------

const char* app_repo_path() {
    if (g_app.demo) return demo_repo_path();
    const i32 i = g_settings.selected_repo;
    return i >= 0 && (u32)i < g_settings.repo_count ? g_settings.repos[i].path : nullptr;
}

const char* app_repo_name() {
    if (g_app.demo) return demo_repo_name();
    const i32 i = g_settings.selected_repo;
    if (i < 0 || (u32)i >= g_settings.repo_count) return nullptr;
    const RepoEntry& r = g_settings.repos[i];
    if (r.alias[0]) return r.alias;
    const char* s = r.path + strlen(r.path);
    while (s > r.path && (s[-1] == '\\' || s[-1] == '/')) --s;     // trailing separators
    const char* e = s;
    while (s > r.path && s[-1] != '\\' && s[-1] != '/') --s;
    static char name[256];
    snprintf(name, sizeof(name), "%.*s", (int)(e - s), s);
    return name[0] ? name : r.path;
}

bool app_has_repo() { return app_repo_path() != nullptr; }

void app_todo(const char* what) {
    snprintf(s_todo_what, sizeof(s_todo_what), "%s", what);
    s_todo_open = true;
}

static void show_err(const char* title, const Err* e) { ui_error_show(title, e->msg, nullptr); }

void app_open_in_editor(const char* path) {
    Err e = {};
    if (!ext_open_in_editor(path, &e)) show_err("Could not open the editor", &e);
}
void app_open_shell(const char* dir) {
    Err e = {};
    if (!ext_open_shell(dir, &e)) show_err("Could not open a terminal", &e);
}
void app_show_in_explorer(const char* path) {
    Err e = {};
    if (!ext_show_in_explorer(path, &e)) show_err("Could not open Explorer", &e);
}
void app_open_url(const char* url) {
    Err e = {};
    if (!ext_open_url(url, &e)) show_err("Could not open the browser", &e);
}

// ---- commands ---------------------------------------------------------------------------------------------

bool cmd_enabled(u8 cmd) {
    if (cmd >= CMD_COUNT) return false;
    return g_cmds[cmd].needs != NEEDS_REPO || app_has_repo();
}

void cmd_run(u8 cmd) {
    if (!cmd_enabled(cmd)) return;
    if (g_app.demo && demo_command(cmd)) return;
    if (g_cmds[cmd].run) g_cmds[cmd].run();
}

void cmd_options() { options_open(); }
void cmd_exit() { g_app.quit = true; }
void cmd_find() { g_app.find_requested = true; }
void cmd_show_changes() { g_app.tab = TAB_CHANGES; }
void cmd_show_history() { g_app.tab = TAB_HISTORY; }
void cmd_go_to_summary() {
    g_app.tab = TAB_CHANGES;
    g_app.focus_summary = true;
}
void cmd_toggle_split() {
    g_settings.diff_split = !g_settings.diff_split;
    settings_dirty();
}
void cmd_toggle_whitespace() {
    g_settings.diff_hide_whitespace = !g_settings.diff_hide_whitespace;
    settings_dirty();
}
void cmd_zoom_in() { ui_zoom(1); }
void cmd_zoom_out() { ui_zoom(-1); }
void cmd_zoom_reset() {
    g_settings.zoom = 1.0f;
    ImGui::GetStyle().FontScaleMain = 1.0f;
    settings_dirty();
}
void cmd_refresh() {
    repo_refresh();
    repo_refresh_github();
    github_refresh();
}
void cmd_open_shell() {
    if (const char* p = app_repo_path()) app_open_shell(p);
}
void cmd_show_in_explorer() {
    if (const char* p = app_repo_path()) app_show_in_explorer(p);
}
void cmd_open_editor() {
    if (const char* p = app_repo_path()) app_open_in_editor(p);
}
void cmd_shortcuts() { g_app.show_shortcuts = true; }
void cmd_about() { g_app.show_about = true; }

// ---- ui.h ---------------------------------------------------------------------------------------------

void ui_dev_flags(const UiDevFlags* f) { s_dev = *f; }

void ui_init(void* hwnd) {
    git_env_init(g_settings.git_path);
    gh_env_init(g_settings.gh_path);
    tasks_init(hwnd, 4);
    if (!s_dev.demo) repo_init(hwnd);
    ImGui::GetStyle().FontScaleMain = g_settings.zoom;
    if (s_dev.split) g_settings.diff_split = true;
    if (s_dev.open[0] && !s_dev.demo) views_dev_open(s_dev.open);
    if (s_dev.demo) {
        g_app.demo = true;
        demo_init(s_dev.demo_dialog);
    } else if (s_dev.view[0]) {
        history_dev_view(s_dev.view);
    }
}

void ui_shutdown() {
    repo_shutdown();
    tasks_shutdown(2000);
    demo_free();
}

bool ui_poll() {
    const bool done = tasks_poll();
    const bool repo = !g_app.demo && repo_poll();
    return done || repo;
}
// Also while a modal's background dimming fades in (a dialog opened by a finished task while idle).
bool ui_busy() {
    const bool dimming = ImGui::GetTopMostPopupModal() && GImGui->DimBgRatio < 1.0f;
    return tasks_busy() || diff_view_busy() || dimming;
}
const char* ui_title() { return app_repo_name(); }

void ui_zoom(i32 dir) {
    static const f32 steps[] = { 0.67f, 0.75f, 0.8f, 0.9f, 1.0f, 1.1f, 1.25f, 1.5f, 1.75f, 2.0f };
    u32 cur = 4;
    for (u32 i = 0; i < ARRAY_COUNT(steps); ++i)
        if (fabsf(steps[i] - g_settings.zoom) < fabsf(steps[cur] - g_settings.zoom)) cur = i;
    if (dir > 0 && cur + 1 < ARRAY_COUNT(steps)) ++cur;
    if (dir < 0 && cur > 0) --cur;
    g_settings.zoom = steps[cur];
    ImGui::GetStyle().FontScaleMain = g_settings.zoom;
    settings_dirty();
}

void ui_app_activated() {
    if (!g_app.demo) repo_app_activated();
}

void ui_files_dropped(const wchar_t* const* paths, u32 count) {
    static char p8[32][MAX_PATH * 3];
    const char* list[32];
    u32 n = 0;
    for (u32 i = 0; i < count && n < ARRAY_COUNT(p8); ++i) {
        const DWORD a = GetFileAttributesW(paths[i]);
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (utf8_from_wide(p8[n], sizeof(p8[n]), paths[i])) { list[n] = p8[n]; ++n; }
    }
    if (n) repo_add_paths(list, n);
}

const wchar_t* ui_take_shot() { return nullptr; }

// ---- menus ------------------------------------------------------------------------------------------------

static void menu_item(u8 cmd, bool checked = false) {
    char keys[64];
    if (ImGui::MenuItem(g_cmds[cmd].name, cmd_keys(cmd, keys, sizeof(keys)), checked, cmd_enabled(cmd))) cmd_run(cmd);
}

void ui_set_theme(ThemeMode t) {
    theme_set_mode(t);
    strncpy_s(g_settings.theme, theme_id(t), _TRUNCATE);
    settings_dirty();
}

static void theme_menu() {
    if (!ImGui::BeginMenu("Theme")) return;
    for (u32 i = 0; i < THEME_COUNT; ++i)
        if (ImGui::MenuItem(theme_name((ThemeMode)i), nullptr, theme_mode() == (ThemeMode)i)) ui_set_theme((ThemeMode)i);
    ImGui::EndMenu();
}

static void draw_menu() {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(10), ui_px(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui_px(7), ui_px(3)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(9), ui_px(6)));     // the menus' popups
    if (!ImGui::BeginMainMenuBar()) {
        ImGui::PopStyleVar(3);
        return;
    }
    if (ImGui::BeginMenu("File")) {
        menu_item(CMD_NEW_REPO);
        menu_item(CMD_ADD_REPO);
        menu_item(CMD_CLONE_REPO);
        ImGui::Separator();
        menu_item(CMD_OPTIONS);
        ImGui::Separator();
        menu_item(CMD_EXIT);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        menu_item(CMD_FIND);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        menu_item(CMD_SHOW_CHANGES, g_app.tab == TAB_CHANGES);
        menu_item(CMD_SHOW_HISTORY, g_app.tab == TAB_HISTORY);
        ImGui::Separator();
        menu_item(CMD_REPO_LIST);
        menu_item(CMD_BRANCH_LIST);
        ImGui::Separator();
        menu_item(CMD_GO_TO_SUMMARY);
        menu_item(CMD_SHOW_STASH);
        ImGui::Separator();
        menu_item(CMD_TOGGLE_SPLIT, g_settings.diff_split);
        menu_item(CMD_TOGGLE_WHITESPACE, g_settings.diff_hide_whitespace);
        theme_menu();
        ImGui::Separator();
        menu_item(CMD_ZOOM_IN);
        menu_item(CMD_ZOOM_OUT);
        menu_item(CMD_ZOOM_RESET);
        ImGui::Separator();
        menu_item(CMD_REFRESH);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Repository")) {
        menu_item(CMD_FETCH);
        menu_item(CMD_PULL);
        menu_item(CMD_PUSH);
        menu_item(CMD_FORCE_PUSH);
        ImGui::Separator();
        menu_item(CMD_VIEW_ON_GITHUB);
        menu_item(CMD_OPEN_SHELL);
        menu_item(CMD_SHOW_IN_EXPLORER);
        menu_item(CMD_OPEN_EDITOR);
        ImGui::Separator();
        menu_item(CMD_REPO_SETTINGS);
        menu_item(CMD_REMOVE_REPO);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Branch")) {
        menu_item(CMD_NEW_BRANCH);
        menu_item(CMD_RENAME_BRANCH);
        menu_item(CMD_DELETE_BRANCH);
        ImGui::Separator();
        menu_item(CMD_DISCARD_ALL);
        menu_item(CMD_STASH_ALL);
        menu_item(CMD_POP_STASH);
        ImGui::Separator();
        menu_item(CMD_UPDATE_FROM_DEFAULT);
        menu_item(CMD_COMPARE_BRANCH);
        menu_item(CMD_MERGE_INTO_CURRENT);
        menu_item(CMD_SQUASH_MERGE);
        menu_item(CMD_REBASE_CURRENT);
        ImGui::Separator();
        menu_item(CMD_COMPARE_ON_GITHUB);
        menu_item(CMD_CREATE_PR);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        menu_item(CMD_SHORTCUTS);
        ImGui::Separator();
        menu_item(CMD_ABOUT);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
    ImGui::PopStyleVar(3);
}

// ---- small app dialogs --------------------------------------------------------------------------------------

static void shortcuts_dialog() {
    if (!ui_modal_begin("##shortcuts", "Keyboard shortcuts", &g_app.show_shortcuts, ui_px(620))) return;
    ImGui::BeginChild("##list", ImVec2(0.0f, ui_px(420)));
    if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        for (u8 g = 0; g < CG_COUNT; ++g) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Dummy(ImVec2(0.0f, g ? ui_px(6) : 0.0f));
            ImGui::PushFont(g_fonts.medium, 0.0f);
            ImGui::TextUnformatted(cmd_group_name(g));
            ImGui::PopFont();
            for (u8 c = 0; c < CMD_COUNT; ++c) {
                if (g_cmds[c].group != g) continue;
                char keys[128] = {}, one[48];
                u32 n = 0;
                for (u32 i = 0; i < g_hotkey_count; ++i) {
                    if (g_hotkeys[i].cmd != c) continue;
                    n += (u32)snprintf(keys + n, sizeof(keys) - n, "%s%s", n ? ", " : "", chord_name(g_hotkeys[i].chord, one, sizeof(one)));
                    if (n >= sizeof(keys)) break;
                }
                if (!keys[0]) continue;
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(g_cmds[c].name);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(g_pal.on_surface_variant, "%s", keys);
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    static const char* const buttons[] = { "Close" };
    ui_modal_buttons(buttons, 1, 0, 0);
    ui_modal_end();
}

// One "name  version / path" row of the About dialog (or the tool's error).
static void about_tool(const char* name, bool ok, const u32 version[3], const char* exe, const char* error) {
    ImGui::PushFont(g_fonts.medium, 0.0f);
    ImGui::TextUnformatted(name);
    ImGui::PopFont();
    ImGui::SameLine(ui_px(64));
    if (!ok) {
        ImGui::TextColored(g_pal.error, "%s", error[0] ? error : "not found");
        return;
    }
    ImGui::Text("%u.%u.%u", version[0], version[1], version[2]);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ui_px(64));
    ImGui::TextColored(g_pal.on_surface_variant, "%s", exe);
}

static void about_link(const char* label, const char* url) {
    if (ImGui::TextLink(label)) app_open_url(url);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) theme_tooltip("%s", url);
}

static void about_dialog() {
    if (!ui_modal_begin("##about", "About Sandcat", &g_app.show_about, ui_px(520))) return;
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.3f));
    ImGui::TextUnformatted("Sandcat");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextColored(g_pal.on_surface_variant, "version " LW_VERSION_STR);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted("A lightweight native Windows client for git and GitHub. It runs your installed git and GitHub CLI: "
                           "logins, credentials and settings stay theirs.");
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(6)));
    ImGui::PushTextWrapPos(0.0f);
    about_tool("git", g_git.ok, g_git.version, g_git.exe, g_git.error);
    about_tool("gh", g_gh.ok, g_gh.version, g_gh.exe, g_gh.error);
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(6)));
    ImGui::TextColored(g_pal.on_surface_variant, "Sandcat is MIT licensed. Built with:");
    about_link("Dear ImGui (MIT)", "https://github.com/ocornut/imgui/blob/master/LICENSE.txt");
    ImGui::SameLine(0.0f, ui_px(16));
    about_link("Inter (SIL OFL 1.1)", "https://github.com/rsms/inter/blob/master/LICENSE.txt");
    ImGui::SameLine(0.0f, ui_px(16));
    about_link("Git for Windows", "https://gitforwindows.org/");
    ImGui::SameLine(0.0f, ui_px(16));
    about_link("GitHub CLI", "https://cli.github.com/");
    static const char* const buttons[] = { "Copy versions", "Close" };
    if (ui_modal_buttons(buttons, 2, 1, 1, true, false, 1u << 0) == 0) {
        char text[2400];
        snprintf(text, sizeof(text), "Sandcat %s\ngit %u.%u.%u (%s)\ngh %u.%u.%u (%s)", LW_VERSION_STR, g_git.version[0], g_git.version[1],
                 g_git.version[2], g_git.ok ? g_git.exe : "not found", g_gh.version[0], g_gh.version[1], g_gh.version[2],
                 g_gh.ok ? g_gh.exe : "not found");
        ImGui::SetClipboardText(text);
    }
    ui_modal_end();
}

static void todo_dialog() {
    if (!ui_modal_begin("##todo", "Not available yet", &s_todo_open, ui_px(440))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("%s is not implemented yet.", s_todo_what);
    ImGui::PopTextWrapPos();
    static const char* const buttons[] = { "OK" };
    ui_modal_buttons(buttons, 1, 0, 0);
    ui_modal_end();
}

// Context menus / dropdowns hold rows and indices of the repository they opened on: when a background task (clone /
// create done, folders dropped) switches repositories, they close (dialogs check their own binding, UiRepoBind).
static void close_popups_on_repo_switch() {
    static char last[1024];
    const char* cur = repo_path();
    if (!cur) cur = "";
    if (!strcmp(last, cur)) return;
    snprintf(last, sizeof(last), "%s", cur);
    ImGui::ClosePopupsExceptModals();
}

void ui_draw(bool* quit) {
    close_popups_on_repo_switch();
    hotkeys_dispatch();
    draw_menu();
    layout_draw(g_app.demo ? &g_demo_views : &g_views);
    options_draw();
    shortcuts_dialog();
    about_dialog();
    todo_dialog();
    ui_errors_draw();
    if (g_app.quit) *quit = true;
}
