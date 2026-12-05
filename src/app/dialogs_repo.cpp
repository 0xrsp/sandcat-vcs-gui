// Repository dialogs: the welcome view, the "repository not found" view, add existing / create new / remove /
// alias, folders dropped on the window. Clone, publish and repository settings have their own files
// (dialog_clone.cpp, dialog_publish.cpp, dialog_repo_settings.cpp); repo_dialogs draws them all.
#include "app/app.h"
#include "app/hotkeys.h"
#include "app/layout.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void repo_select_path(const char* path) {
    char p[1024];
    snprintf(p, sizeof(p), "%s", path);
    tb_path_native(p);
    const i32 idx = settings_add_repo(p);
    if (idx >= 0) g_settings.selected_repo = idx;
    settings_dirty();
    toolbar_repo_meta_reload();
}

// ---- welcome / unavailable ------------------------------------------------------------------------------------------

void repo_welcome_view() {
    static const char* const buttons[] = { "Clone a repository...", "Create a new repository...", "Add an existing repository..." };
    char k0[32], k1[32], k2[32], text[400];
    snprintf(text, sizeof(text), "Clone one (%s), create a new one (%s) or add one you already have (%s); the + of REPOSITORIES "
             "offers the same. You can also drop a repository folder on this window.",
             cmd_keys(CMD_CLONE_REPO, k0, sizeof(k0)), cmd_keys(CMD_NEW_REPO, k1, sizeof(k1)), cmd_keys(CMD_ADD_REPO, k2, sizeof(k2)));
    switch (layout_empty(ICON_REPO, "No repository open", text, buttons, 3)) {
        case 0: cmd_clone_repo(); break;
        case 1: cmd_new_repo(); break;
        case 2: cmd_add_repo(); break;
        default: break;
    }
}

bool repo_unavailable() { return repo_state() == REPO_MISSING || repo_state() == REPO_ERROR; }

static void located(void*, const char* path) {
    const i32 i = g_settings.selected_repo;
    if (!path || i < 0 || (u32)i >= g_settings.repo_count) return;
    strncpy_s(g_settings.repos[i].path, path, _TRUNCATE);
    tb_path_native(g_settings.repos[i].path);
    settings_dirty();       // repo_poll sees the new path and opens it
    toolbar_repo_meta_reload();
}

void repo_unavailable_view() {
    const bool missing = repo_state() == REPO_MISSING;
    char title[300];
    snprintf(title, sizeof(title), missing ? "Can't find \"%s\"" : "\"%s\" can't be opened", app_repo_name() ? app_repo_name() : "");
    static const char* const buttons[] = { "Locate...", "Try again", "Remove from the list" };
    char text[1400];
    snprintf(text, sizeof(text), "%s%sLocate points the entry at the folder where the repository is now; removing it from the list "
             "deletes nothing on disk.", repo_error(), repo_error()[0] ? "\n" : "");
    switch (layout_empty(missing ? ICON_WARN : ICON_ERROR, title, text, buttons, 3)) {
        case 0: app_pick_folder("Locate the repository", g_settings.clone_dir, located, nullptr); break;
        case 1: repo_reopen(); break;
        case 2:
            if (g_settings.selected_repo >= 0) settings_remove_repo((u32)g_settings.selected_repo);
            toolbar_repo_meta_reload();
            break;
        default: break;
    }
}

// ---- add existing --------------------------------------------------------------------------------------------------------

namespace {
struct AddCheckReq {
    u32 token;
    char path[1024];
    TbAddCheck result;
    bool ok;
};
}  // namespace

static bool s_add_open;
static char s_add_path[1024];
static char s_add_checked[1024];        // path of s_add_result
static TbAddCheck s_add_result;
static bool s_add_result_ok, s_add_checking;
static char s_add_error[512];
static u32 s_add_token;

static void add_check_work(TaskCtx* t) {
    AddCheckReq* r = (AddCheckReq*)t->user;
    r->ok = tb_add_check(r->path, &r->result, &t->err);
    t->ok = true;
}

static void add_check_done(TaskCtx* t) {
    AddCheckReq* r = (AddCheckReq*)t->user;
    if (r->token == s_add_token) {
        s_add_checking = false;
        snprintf(s_add_checked, sizeof(s_add_checked), "%s", r->path);
        s_add_result = r->result;
        s_add_result_ok = r->ok;
        snprintf(s_add_error, sizeof(s_add_error), "%s", r->ok ? "" : t->err.msg);
    }
    free(r);
}

static void add_check_start() {
    if (s_add_checking || !strcmp(s_add_checked, s_add_path)) return;
    AddCheckReq* r = (AddCheckReq*)calloc(1, sizeof(AddCheckReq));
    if (!r) return;
    r->token = ++s_add_token;
    snprintf(r->path, sizeof(r->path), "%s", s_add_path);
    const TaskDesc d = { "Checking the folder", "", TASK_READ, add_check_work, add_check_done, r };
    if (task_start(&d)) s_add_checking = true;
    else free(r);
}

void add_dialog_open(const char* path) {
    snprintf(s_add_path, sizeof(s_add_path), "%s", path ? path : "");
    s_add_checked[0] = 0;
    s_add_result = {};
    s_add_open = true;
}

static void add_picked(void*, const char* path) {
    if (path) snprintf(s_add_path, sizeof(s_add_path), "%s", path);
}

static bool listed(const char* path) {
    for (u32 i = 0; i < g_settings.repo_count; ++i)
        if (!_stricmp(g_settings.repos[i].path, path)) return true;
    return false;
}

static void add_dialog() {
    if (!ui_modal_begin("##add_repo", "Add local repository", &s_add_open, ui_px(480))) return;
    ui_form_label("Local path");
    if (ui_path_field("##add_path", "C:\\path\\to\\repository", s_add_path, sizeof(s_add_path)))
        app_pick_folder("Add an existing repository", s_add_path[0] ? s_add_path : g_settings.clone_dir, add_picked, nullptr);
    if (s_add_path[0]) add_check_start();
    const bool current = s_add_path[0] && !strcmp(s_add_checked, s_add_path);
    const u8 kind = current ? s_add_result.kind : 0xFF;
    bool can_add = false;
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    char text[1400];
    if (!s_add_path[0]) {
        ui_form_hint("Choose the folder of a git repository on this computer, or drop it on the window.");
    } else if (!current) {
        ui_form_hint("Checking...");
    } else if (!s_add_result_ok) {
        ui_form_note(BANNER_ERROR, s_add_error);
    } else {
        switch (kind) {
            case GIT_PATH_MISSING: ui_form_note(BANNER_ERROR, "This folder doesn't exist."); break;
            case GIT_PATH_NOT_DIR: ui_form_note(BANNER_ERROR, "This is a file, not a folder."); break;
            case GIT_PATH_BARE: ui_form_note(BANNER_ERROR, "This is a bare repository (no working files), so it can't be added."); break;
            case GIT_PATH_GIT_DIR: ui_form_note(BANNER_ERROR, "This is inside a .git folder: choose the repository's own folder."); break;
            case GIT_PATH_NOT_REPO: {
                ui_form_note(BANNER_WARN, "This folder isn't a git repository. Would you like to create a repository here instead?");
                ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
                if (ImGui::Button("Create a repository here")) {
                    char parent[1024], name[256];
                    snprintf(parent, sizeof(parent), "%s", s_add_path);
                    tb_path_native(parent);
                    tb_path_leaf(parent, name, sizeof(name));
                    if (char* sl = strrchr(parent, '\\')) *(sl == parent + 2 && parent[1] == ':' ? sl + 1 : sl) = 0;
                    s_add_open = false;
                    create_dialog_open(parent, name);
                }
                break;
            }
            case GIT_PATH_REPO_SUBDIR:
                snprintf(text, sizeof(text), "This folder is inside the repository at %s: that repository will be added.", s_add_result.toplevel);
                ui_form_note(BANNER_INFO, text);
                can_add = true;
                break;
            default: can_add = true; break;
        }
        if (can_add && listed(s_add_result.toplevel)) {
            ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
            ui_form_note(BANNER_INFO, "This repository is already in your list: adding selects it.");
        }
    }
    static const char* const buttons[] = { "Cancel", "Add repository" };
    if (ui_modal_buttons(buttons, 2, 1, 0, can_add) == 1 && can_add) repo_select_path(s_add_result.toplevel);
    ui_modal_end();
}

// ---- create new ------------------------------------------------------------------------------------------------------

namespace {
struct CreateTask {
    TbCreateReq req;
    char dir[1100];
    bool created;
};
}  // namespace

static bool s_create_open, s_create_running;
static TbCreateReq s_create;

void create_dialog_open(const char* parent, const char* name) {
    s_create = {};
    snprintf(s_create.parent, sizeof(s_create.parent), "%s", parent && parent[0] ? parent : g_settings.clone_dir);
    snprintf(s_create.name, sizeof(s_create.name), "%s", name ? name : "");
    s_create.readme = true;
    s_create_open = true;
}

static void create_work(TaskCtx* t) {
    CreateTask* c = (CreateTask*)t->user;
    t->ok = tb_create_repo(&c->req, c->dir, sizeof(c->dir), &c->created, &t->err);
}

static void create_done(TaskCtx* t) {
    CreateTask* c = (CreateTask*)t->user;
    s_create_running = false;
    if (c->created) {
        repo_select_path(c->dir);
        s_create_open = false;
    }
    if (!t->ok && !task_was_cancelled(t))
        ui_error_show(c->created ? "The repository was created, but the first commit failed" : "Creating the repository failed", t->err.msg, nullptr);
    free(c);
}

static void create_picked(void*, const char* path) {
    if (path) snprintf(s_create.parent, sizeof(s_create.parent), "%s", path);
}

static void create_dialog() {
    if (!ui_modal_begin("##create_repo", "Create a new repository", &s_create_open, ui_px(480))) return;
    ui_form_label("Name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##name", "repository-name", s_create.name, sizeof(s_create.name));
    ui_form_gap();
    ui_form_label("Description");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##desc", "Optional, goes into the README", s_create.description, sizeof(s_create.description));
    ui_form_gap();
    ui_form_label("Local path");
    if (ui_path_field("##parent", "Folder", s_create.parent, sizeof(s_create.parent)))
        app_pick_folder("Create the repository in", s_create.parent, create_picked, nullptr);
    const bool name_ok = tb_folder_name_valid(s_create.name);
    char full[1400];
    if (s_create.name[0] && !name_ok) {
        ui_form_note(BANNER_ERROR, "This name can't be used as a folder name (no \\ / : * ? \" < > | and no trailing dot).");
    } else if (name_ok && tb_path_join(s_create.parent, s_create.name, full, sizeof(full))) {
        char line[1500];
        snprintf(line, sizeof(line), "The repository will be created at %s", full);
        ui_form_hint(line);
    }
    ui_form_gap();
    ImGui::Checkbox("Initialize this repository with a README", &s_create.readme);
    ui_form_gap();
    ui_form_label("Git ignore");
    ImGui::SetNextItemWidth(ui_px(240));
    if (ImGui::BeginCombo("##ignore", tb_gitignore_name(s_create.gitignore))) {
        for (u32 i = 0; i < tb_gitignore_count(); ++i)
            if (ImGui::Selectable(tb_gitignore_name(i), i == s_create.gitignore)) s_create.gitignore = i;
        ImGui::EndCombo();
    }
    if (s_create_running) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Creating the repository...");
    }
    const bool can = name_ok && s_create.parent[0] && !s_create_running;
    static const char* const buttons[] = { "Cancel", "Create repository" };
    const i32 r = ui_modal_buttons(buttons, 2, 1, 0, can, false, 1u << 1);
    if (r == 1 && can) {
        CreateTask* c = (CreateTask*)calloc(1, sizeof(CreateTask));
        if (c) {
            c->req = s_create;
            tb_path_join(s_create.parent, s_create.name, full, sizeof(full));
            const TaskDesc d = { "Creating the repository", full, TASK_WRITE, create_work, create_done, c };
            if (task_start(&d)) s_create_running = true;
            else free(c);
        }
    }
    ui_modal_end();
}

// ---- remove / alias --------------------------------------------------------------------------------------------------

static bool s_remove_open, s_alias_open;
static u32 s_target;
static char s_target_path[1024];        // the entry's path at open: the list may change under the dialog
static char s_alias[128];

// The list entry the dialog was opened for is still at s_target.
static bool target_valid() { return s_target < g_settings.repo_count && !_stricmp(g_settings.repos[s_target].path, s_target_path); }

void remove_dialog_open(u32 index) {
    if (index >= g_settings.repo_count) return;
    s_target = index;
    snprintf(s_target_path, sizeof(s_target_path), "%s", g_settings.repos[index].path);
    s_remove_open = true;
}

void alias_dialog_open(u32 index) {
    if (index >= g_settings.repo_count) return;
    s_target = index;
    snprintf(s_target_path, sizeof(s_target_path), "%s", g_settings.repos[index].path);
    snprintf(s_alias, sizeof(s_alias), "%s", g_settings.repos[index].alias);
    s_alias_open = true;
}

static void remove_dialog() {
    if (!ui_modal_begin("##remove_repo", "Remove repository", &s_remove_open, ui_px(440))) return;
    if (!target_valid()) {
        s_remove_open = false;
        ui_modal_end();
        return;
    }
    char name[160];
    const RepoEntry& r = g_settings.repos[s_target];
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Remove \"%s\" from the list?", r.alias[0] ? r.alias : tb_path_leaf(r.path, name, sizeof(name)));
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    char line[1200];
    snprintf(line, sizeof(line), "The folder and its files stay on disk: %s", r.path);
    ui_form_hint(line);
    ImGui::PopTextWrapPos();
    static const char* const buttons[] = { "Cancel", "Remove" };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) {
        settings_remove_repo(s_target);
        toolbar_repo_meta_reload();
    }
    ui_modal_end();
}

static void alias_dialog() {
    if (!ui_modal_begin("##alias", "Repository alias", &s_alias_open, ui_px(400))) return;
    if (!target_valid()) {
        s_alias_open = false;
        ui_modal_end();
        return;
    }
    char name[160];
    char line[400];
    snprintf(line, sizeof(line), "The name shown for %s in this app (the folder isn't renamed). Empty = the folder name.",
             tb_path_leaf(g_settings.repos[s_target].path, name, sizeof(name)));
    ui_form_hint(line);
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##alias", name, s_alias, sizeof(s_alias));
    static const char* const buttons[] = { "Cancel", "Save" };
    if (ui_modal_buttons(buttons, 2, 1, 0) == 1) {
        snprintf(g_settings.repos[s_target].alias, sizeof(g_settings.repos[s_target].alias), "%s", s_alias);
        settings_dirty();
    }
    ui_modal_end();
}

// ---- dropped folders ---------------------------------------------------------------------------------------------------

namespace {
struct DropReq {
    u32 count;
    char paths[32][1024];
    TbAddCheck checks[32];
    bool ok[32];
};
}  // namespace

static void drop_work(TaskCtx* t) {
    DropReq* r = (DropReq*)t->user;
    for (u32 i = 0; i < r->count && !task_was_cancelled(t); ++i) r->ok[i] = tb_add_check(r->paths[i], &r->checks[i], nullptr);
    t->ok = true;
}

static void drop_done(TaskCtx* t) {
    DropReq* r = (DropReq*)t->user;
    const char* not_repo = nullptr;
    for (u32 i = 0; i < r->count && t->ok; ++i) {
        const u8 k = r->checks[i].kind;
        if (r->ok[i] && (k == GIT_PATH_REPO_ROOT || k == GIT_PATH_REPO_SUBDIR)) repo_select_path(r->checks[i].toplevel);
        else if (!not_repo) not_repo = r->paths[i];
    }
    if (not_repo) add_dialog_open(not_repo);     // explains why, offers "create a repository here"
    free(r);
}

void repo_add_paths(const char* const* paths, u32 count) {
    DropReq* r = (DropReq*)calloc(1, sizeof(DropReq));
    if (!r) return;
    for (u32 i = 0; i < count && r->count < ARRAY_COUNT(r->paths); ++i) snprintf(r->paths[r->count++], sizeof(r->paths[0]), "%s", paths[i]);
    const TaskDesc d = { "Adding repositories", "", TASK_READ, drop_work, drop_done, r };
    if (!task_start(&d)) free(r);
}

// ---- commands + per-frame ----------------------------------------------------------------------------------------------

void repo_dialogs() {
    add_dialog();
    create_dialog();
    remove_dialog();
    alias_dialog();
    clone_dialog_draw();
    publish_dialog_draw();
    repo_settings_draw();
    toolbar_dialogs();
}

void cmd_new_repo() { create_dialog_open(nullptr, nullptr); }
void cmd_add_repo() { add_dialog_open(nullptr); }
void cmd_clone_repo() { clone_dialog_open(CLONE_TAB_GITHUB, nullptr); }
void cmd_remove_repo() {
    if (g_settings.selected_repo >= 0) remove_dialog_open((u32)g_settings.selected_repo);
}
void cmd_repo_settings() { repo_settings_open(RSP_REMOTE); }
void repo_identity_open() { repo_settings_open(RSP_IDENTITY); }

bool repo_dev_open(const char* name) {
    if (!strncmp(name, "add", 3) && (!name[3] || name[3] == ':')) add_dialog_open(name[3] ? name + 4 : app_repo_path());
    else if (!strcmp(name, "create")) create_dialog_open(nullptr, "my-new-project");
    else if (!strcmp(name, "remove")) cmd_remove_repo();
    else if (!strcmp(name, "alias")) { if (g_settings.selected_repo >= 0) alias_dialog_open((u32)g_settings.selected_repo); }
    else if (!strcmp(name, "clone")) clone_dialog_open(CLONE_TAB_GITHUB, nullptr);
    else if (!strncmp(name, "clone-run:", 10)) clone_dev_run(name + 10);
    else if (!strncmp(name, "clone-url", 9)) clone_dialog_open(CLONE_TAB_URL, name[9] == ':' ? name + 10 : "octocat/Hello-World");
    else if (!strcmp(name, "publish")) publish_dialog_open();
    else if (!strcmp(name, "settings")) repo_settings_open(RSP_REMOTE);
    else if (!strcmp(name, "settings-fork")) repo_settings_open(RSP_FORK);
    else if (!strcmp(name, "settings-ignore")) repo_settings_open(RSP_IGNORE);
    else if (!strcmp(name, "settings-identity")) repo_settings_open(RSP_IDENTITY);
    else return false;
    return true;
}
