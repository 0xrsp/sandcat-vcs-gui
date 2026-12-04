// Repository dialogs: add / create / clone / remove, repository settings, the welcome view (Phase 2 H owns this file).
#include "app/app.h"
#include "app/hotkeys.h"
#include "app/repo.h"
#include "app/settings.h"
#include <stdio.h>
#include <string.h>
#include "app/views.h"
#include "app/widgets.h"

void repo_welcome_view() {
    char k0[32], k1[32], k2[32];
    const UiEmptyAction actions[] = {
        { "Clone a repository", "From GitHub or any URL", cmd_keys(CMD_CLONE_REPO, k0, sizeof(k0)), ICON_CLONE },
        { "Create a new repository", "In a new folder on this computer", cmd_keys(CMD_NEW_REPO, k1, sizeof(k1)), ICON_PLUS },
        { "Add an existing repository", "A folder that already has a git repository", cmd_keys(CMD_ADD_REPO, k2, sizeof(k2)), ICON_FOLDER },
    };
    switch (ui_empty_state(ICON_REPO, "Let's get started",
                           "Add a repository to work on: clone one, create a new one, or add one you already have. "
                           "You can also drop a repository folder on this window.",
                           actions, 3)) {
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
    settings_dirty();       // repo_poll sees the new path and opens it
}

void repo_unavailable_view() {
    const bool missing = repo_state() == REPO_MISSING;
    char title[300];
    snprintf(title, sizeof(title), missing ? "Can't find \"%s\"" : "\"%s\" can't be opened", app_repo_name() ? app_repo_name() : "");
    const UiEmptyAction actions[] = {
        { "Locate...", "Choose the folder where the repository is now", nullptr, ICON_FOLDER },
        { "Try again", nullptr, nullptr, ICON_SYNC },
        { "Remove from the list", "Nothing on disk is deleted", nullptr, ICON_X },
    };
    switch (ui_empty_state(missing ? ICON_WARN : ICON_ERROR, title, repo_error(), actions, 3)) {
        case 0: app_pick_folder("Locate the repository", g_settings.clone_dir, located, nullptr); break;
        case 1: repo_reopen(); break;
        case 2:
            if (g_settings.selected_repo >= 0) settings_remove_repo((u32)g_settings.selected_repo);
            break;
        default: break;
    }
}

void repo_dialogs() {}

static void added(void*, const char* path) {
    if (!path) return;
    const char* paths[] = { path };
    repo_add_paths(paths, 1);
}

void cmd_new_repo() { app_todo("Create a new repository"); }
void cmd_add_repo() { app_pick_folder("Add an existing repository", g_settings.clone_dir, added, nullptr); }
void cmd_clone_repo() { app_todo("Clone a repository"); }
void cmd_remove_repo() { app_todo("Remove a repository from the list"); }
void cmd_repo_settings() { app_todo("Repository settings"); }

void repo_add_paths(const char* const* paths, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        const i32 idx = settings_add_repo(paths[i]);
        if (idx >= 0) g_settings.selected_repo = idx;
    }
    settings_dirty();
}
