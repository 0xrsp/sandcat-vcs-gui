// Changes tab: changed files with per-file / per-line selection, the selected file's diff, discard, stash
// (Phase 2 F owns this file).
#include "app/app.h"
#include "app/file_list.h"
#include "app/hotkeys.h"
#include "app/views.h"
#include "app/widgets.h"

u32 changes_count() { return 0; }

void changes_sidebar() {
    static FileListState st = { -1 };
    const FileListDesc d = { 0, nullptr, nullptr, nullptr, true, true, CHECK_OFF, "No local changes" };
    file_list_draw("##changes", &d, &st, ImGui::GetContentRegionAvail());
}

void changes_content() {
    char k0[32], k1[32], k2[32];
    const UiEmptyAction actions[] = {
        { "Open the repository in your editor", nullptr, cmd_keys(CMD_OPEN_EDITOR, k0, sizeof(k0)), ICON_FILE },
        { "View the files in Explorer", nullptr, cmd_keys(CMD_SHOW_IN_EXPLORER, k1, sizeof(k1)), ICON_FOLDER },
        { "Open a terminal here", nullptr, cmd_keys(CMD_OPEN_SHELL, k2, sizeof(k2)), ICON_CHEVRON_RIGHT },
    };
    switch (ui_empty_state(ICON_CHECK, "No local changes", "There are no uncommitted changes in this repository.", actions, 3)) {
        case 0: cmd_open_editor(); break;
        case 1: cmd_show_in_explorer(); break;
        case 2: cmd_open_shell(); break;
        default: break;
    }
}

void changes_banners() {}
void changes_dialogs() {}
void cmd_discard_all() { app_todo("Discard all changes"); }
void cmd_stash_all() { app_todo("Stash all changes"); }
void cmd_show_stash() { app_todo("Stashed changes"); }
