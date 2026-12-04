#include "app/settings.h"
#include "core/file.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Settings g_settings;
static char s_path[MAX_PATH * 3];
static bool s_disabled;

static void defaults() {
    g_settings = {};
    strcpy_s(g_settings.theme, "system");
    g_settings.zoom = 1.0f;
    g_settings.sidebar_width = 320.0f;
    g_settings.nav_width = 210.0f;
    g_settings.nav_collapsed = 0;
    g_settings.nav_split = 0.3f;
    g_settings.diff_tab_size = 4;
    g_settings.confirm_discard = true;
    g_settings.confirm_force_push = true;
    g_settings.auto_fetch_minutes = 30;
    g_settings.selected_repo = -1;
    // Default clone folder: %USERPROFILE%\Documents\GitHub (as GitHub Desktop).
    PWSTR docs = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
        char d8[MAX_PATH * 3];
        utf8_from_wide(d8, sizeof(d8), docs);
        snprintf(g_settings.clone_dir, sizeof(g_settings.clone_dir), "%s\\GitHub", d8);
    }
    CoTaskMemFree(docs);
}

// Portable when lw-gh-gui.ini sits next to the exe, else the roaming app data folder.
static void find_path(const wchar_t* override_path) {
    wchar_t path[MAX_PATH];
    if (override_path) {
        wcsncpy_s(path, override_path, _TRUNCATE);
    } else {
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash) wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"lw-gh-gui.ini");
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            PWSTR appdata = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
                swprintf(path, MAX_PATH, L"%s\\lw-gh-gui", appdata);
                CreateDirectoryW(path, nullptr);
                wcscat_s(path, L"\\lw-gh-gui.ini");
            }
            CoTaskMemFree(appdata);
        }
    }
    utf8_from_wide(s_path, sizeof(s_path), path);
}

// ---- ImGui settings handler: [LwGh][Settings], [LwGh][Repos] ----

static void* read_open(ImGuiContext*, ImGuiSettingsHandler*, const char* name) {
    if (!strcmp(name, "Settings")) return (void*)1;
    if (!strcmp(name, "Repos")) {
        g_settings.repo_count = 0;
        return (void*)2;
    }
    return nullptr;
}

static void read_line(ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
    const char* eq = strchr(line, '=');
    if (!eq) return;
    const size_t klen = (size_t)(eq - line);
    const char* v = eq + 1;
    auto key = [&](const char* k) { return strlen(k) == klen && !strncmp(line, k, klen); };
    if (entry == (void*)2) {
        // Repo=<path>|<alias>
        if (key("Repo") && g_settings.repo_count < REPOS_MAX && *v) {
            RepoEntry* r = &g_settings.repos[g_settings.repo_count++];
            const char* bar = strchr(v, '|');
            const size_t plen = bar ? (size_t)(bar - v) : strlen(v);
            strncpy_s(r->path, v, plen < sizeof(r->path) ? plen : sizeof(r->path) - 1);
            r->alias[0] = 0;
            if (bar) strncpy_s(r->alias, bar + 1, _TRUNCATE);
        }
        return;
    }
    int a, b, c, d, m;
    if (key("Theme")) strncpy_s(g_settings.theme, v, _TRUNCATE);
    else if (key("Zoom")) {
        const f32 z = (f32)atof(v);
        g_settings.zoom = z >= 0.5f && z <= 3.0f ? z : 1.0f;
    } else if (key("Window") && sscanf(v, "%d,%d,%d,%d,%d", &a, &b, &c, &d, &m) == 5 && c > 100 && d > 100) {
        g_settings.has_placement = true;
        g_settings.x = a; g_settings.y = b; g_settings.w = c; g_settings.h = d;
        g_settings.maximized = m != 0;
    } else if (key("GitPath")) strncpy_s(g_settings.git_path, v, _TRUNCATE);
    else if (key("GhPath")) strncpy_s(g_settings.gh_path, v, _TRUNCATE);
    else if (key("Editor")) strncpy_s(g_settings.editor_cmd, v, _TRUNCATE);
    else if (key("Shell")) strncpy_s(g_settings.shell_cmd, v, _TRUNCATE);
    else if (key("SidebarWidth")) {
        const f32 w = (f32)atof(v);
        g_settings.sidebar_width = w >= 150.0f && w <= 2000.0f ? w : 320.0f;
    } else if (key("NavWidth")) {
        const f32 w = (f32)atof(v);
        g_settings.nav_width = w >= 120.0f && w <= 1000.0f ? w : 210.0f;
    } else if (key("NavCollapsed")) g_settings.nav_collapsed = (u32)strtoul(v, nullptr, 10);
    else if (key("NavSplit")) {
        const f32 r = (f32)atof(v);
        g_settings.nav_split = r >= 0.05f && r <= 0.95f ? r : 0.3f;
    }
    else if (key("DiffSplit")) g_settings.diff_split = atoi(v) != 0;
    else if (key("DiffHideWhitespace")) g_settings.diff_hide_whitespace = atoi(v) != 0;
    else if (key("DiffTabSize")) {
        const int t = atoi(v);
        g_settings.diff_tab_size = t >= 1 && t <= 16 ? (u32)t : 4;
    } else if (key("ConfirmDiscard")) g_settings.confirm_discard = atoi(v) != 0;
    else if (key("ConfirmForcePush")) g_settings.confirm_force_push = atoi(v) != 0;
    else if (key("AutoFetchMinutes")) {
        const int t = atoi(v);
        g_settings.auto_fetch_minutes = t >= 0 && t <= 24 * 60 ? (u32)t : 30;
    } else if (key("SelectedRepo")) g_settings.selected_repo = atoi(v);
    else if (key("CloneDir")) strncpy_s(g_settings.clone_dir, v, _TRUNCATE);
}

static void apply_all(ImGuiContext*, ImGuiSettingsHandler*) {
    if (g_settings.selected_repo >= (i32)g_settings.repo_count) g_settings.selected_repo = g_settings.repo_count ? 0 : -1;
}

// One ini line per value: a line break inside a value (a pasted alias / command) would start a line of its own
// ("Editor=..." injected through an alias). Control characters become spaces. Returns a rotating buffer.
static const char* ini_value(const char* s) {
    static char bufs[6][1100];
    static u32 next;
    char* b = bufs[next++ % ARRAY_COUNT(bufs)];
    u32 n = 0;
    for (; s && *s && n + 1 < sizeof(bufs[0]); ++s) b[n++] = (u8)*s < 0x20 || *s == 0x7F ? ' ' : *s;
    b[n] = 0;
    return b;
}

static void write_all(ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* out) {
    const Settings& s = g_settings;
    out->appendf("[%s][Settings]\n", h->TypeName);
    out->appendf("Theme=%s\n", ini_value(s.theme));
    out->appendf("Zoom=%.2f\n", s.zoom);
    if (s.has_placement) out->appendf("Window=%d,%d,%d,%d,%d\n", s.x, s.y, s.w, s.h, s.maximized ? 1 : 0);
    out->appendf("GitPath=%s\n", ini_value(s.git_path));
    out->appendf("GhPath=%s\n", ini_value(s.gh_path));
    out->appendf("Editor=%s\n", ini_value(s.editor_cmd));
    out->appendf("Shell=%s\n", ini_value(s.shell_cmd));
    out->appendf("SidebarWidth=%.0f\n", s.sidebar_width);
    out->appendf("NavWidth=%.0f\nNavCollapsed=%u\nNavSplit=%.3f\n", s.nav_width, s.nav_collapsed, s.nav_split);
    out->appendf("DiffSplit=%d\nDiffHideWhitespace=%d\nDiffTabSize=%u\n", s.diff_split ? 1 : 0, s.diff_hide_whitespace ? 1 : 0,
                 s.diff_tab_size);
    out->appendf("ConfirmDiscard=%d\nConfirmForcePush=%d\n", s.confirm_discard ? 1 : 0, s.confirm_force_push ? 1 : 0);
    out->appendf("AutoFetchMinutes=%u\n", s.auto_fetch_minutes);
    out->appendf("SelectedRepo=%d\n", s.selected_repo);
    out->appendf("CloneDir=%s\n", ini_value(s.clone_dir));
    out->append("\n");
    out->appendf("[%s][Repos]\n", h->TypeName);
    for (u32 i = 0; i < s.repo_count; ++i)
        out->appendf("Repo=%s%s%s\n", ini_value(s.repos[i].path), s.repos[i].alias[0] ? "|" : "", ini_value(s.repos[i].alias));
    out->append("\n");
}

void settings_init(const wchar_t* path, bool disabled) {
    defaults();
    s_disabled = disabled && !path;
    ImGuiSettingsHandler h;
    h.TypeName = "LwGh";
    h.TypeHash = ImHashStr("LwGh");
    h.ReadOpenFn = read_open;
    h.ReadLineFn = read_line;
    h.ApplyAllFn = apply_all;
    h.WriteAllFn = write_all;
    ImGui::AddSettingsHandler(&h);
    ImGuiIO& io = ImGui::GetIO();
    if (s_disabled) {
        s_path[0] = 0;
        io.IniFilename = nullptr;
        return;
    }
    find_path(path);
    io.IniFilename = s_path[0] ? s_path : nullptr;
    if (s_path[0]) ImGui::LoadIniSettingsFromDisk(s_path);
}

const char* settings_path() { return s_path; }

void settings_dirty() {
    if (ImGui::GetCurrentContext()) ImGui::MarkIniSettingsDirty();
}

void settings_save() {
    if (!s_disabled && s_path[0]) ImGui::SaveIniSettingsToDisk(s_path);
}

i32 settings_add_repo(const char* path8) {
    for (u32 i = 0; i < g_settings.repo_count; ++i)
        if (!_stricmp(g_settings.repos[i].path, path8)) return (i32)i;
    if (g_settings.repo_count >= REPOS_MAX) return -1;
    RepoEntry* r = &g_settings.repos[g_settings.repo_count];
    *r = {};
    strncpy_s(r->path, path8, _TRUNCATE);
    settings_dirty();
    return (i32)g_settings.repo_count++;
}

void settings_remove_repo(u32 index) {
    if (index >= g_settings.repo_count) return;
    memmove(&g_settings.repos[index], &g_settings.repos[index + 1], (g_settings.repo_count - index - 1) * sizeof(RepoEntry));
    --g_settings.repo_count;
    if (g_settings.selected_repo == (i32)index) g_settings.selected_repo = g_settings.repo_count ? 0 : -1;
    else if (g_settings.selected_repo > (i32)index) --g_settings.selected_repo;
    settings_dirty();
}
