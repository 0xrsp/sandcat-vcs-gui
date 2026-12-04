#include "app/hotkeys.h"
#include "app/views.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <stdio.h>
#include <string.h>

const CmdDesc g_cmds[CMD_COUNT] = {
    { "New repository...", CG_FILE, NEEDS_NONE, cmd_new_repo },
    { "Add local repository...", CG_FILE, NEEDS_NONE, cmd_add_repo },
    { "Clone repository...", CG_FILE, NEEDS_NONE, cmd_clone_repo },
    { "Options...", CG_FILE, NEEDS_NONE, cmd_options },
    { "Exit", CG_FILE, NEEDS_NONE, cmd_exit },

    { "Find", CG_EDIT, NEEDS_REPO, cmd_find },

    { "Show changes", CG_VIEW, NEEDS_REPO, cmd_show_changes },
    { "Show history", CG_VIEW, NEEDS_REPO, cmd_show_history },
    { "Go to repositories", CG_VIEW, NEEDS_NONE, cmd_show_repo_list },
    { "Go to branches", CG_VIEW, NEEDS_REPO, cmd_show_branch_list },
    { "Go to summary", CG_VIEW, NEEDS_REPO, cmd_go_to_summary },
    { "Show stashed changes", CG_VIEW, NEEDS_REPO, cmd_show_stash },
    { "Split diff", CG_VIEW, NEEDS_NONE, cmd_toggle_split },
    { "Hide whitespace changes", CG_VIEW, NEEDS_NONE, cmd_toggle_whitespace },
    { "Zoom in", CG_VIEW, NEEDS_NONE, cmd_zoom_in },
    { "Zoom out", CG_VIEW, NEEDS_NONE, cmd_zoom_out },
    { "Reset zoom", CG_VIEW, NEEDS_NONE, cmd_zoom_reset },
    { "Refresh", CG_VIEW, NEEDS_REPO, cmd_refresh },

    { "Push", CG_REPOSITORY, NEEDS_REPO, cmd_push },
    { "Pull", CG_REPOSITORY, NEEDS_REPO, cmd_pull },
    { "Fetch", CG_REPOSITORY, NEEDS_REPO, cmd_fetch },
    { "Force push...", CG_REPOSITORY, NEEDS_REPO, cmd_force_push },
    { "Remove...", CG_REPOSITORY, NEEDS_REPO, cmd_remove_repo },
    { "View on GitHub", CG_REPOSITORY, NEEDS_REPO, cmd_view_on_github },
    { "Open in terminal", CG_REPOSITORY, NEEDS_REPO, cmd_open_shell },
    { "Show in Explorer", CG_REPOSITORY, NEEDS_REPO, cmd_show_in_explorer },
    { "Open in editor", CG_REPOSITORY, NEEDS_REPO, cmd_open_editor },
    { "Repository settings...", CG_REPOSITORY, NEEDS_REPO, cmd_repo_settings },

    { "New branch...", CG_BRANCH, NEEDS_REPO, cmd_new_branch },
    { "Rename...", CG_BRANCH, NEEDS_REPO, cmd_rename_branch },
    { "Delete...", CG_BRANCH, NEEDS_REPO, cmd_delete_branch },
    { "Discard all changes...", CG_BRANCH, NEEDS_REPO, cmd_discard_all },
    { "Stash all changes", CG_BRANCH, NEEDS_REPO, cmd_stash_all },
    { "Pop stash", CG_BRANCH, NEEDS_REPO, cmd_pop_stash },
    { "Update from default branch", CG_BRANCH, NEEDS_REPO, cmd_update_from_default },
    { "Compare to branch", CG_BRANCH, NEEDS_REPO, cmd_compare_branch },
    { "Merge into current branch...", CG_BRANCH, NEEDS_REPO, cmd_merge_into_current },
    { "Squash and merge into current branch...", CG_BRANCH, NEEDS_REPO, cmd_squash_merge },
    { "Rebase current branch...", CG_BRANCH, NEEDS_REPO, cmd_rebase_current },
    { "Compare on GitHub", CG_BRANCH, NEEDS_REPO, cmd_compare_on_github },
    { "Create pull request", CG_BRANCH, NEEDS_REPO, cmd_create_pr },

    { "Commit", CG_CHANGES, NEEDS_REPO, cmd_commit },

    { "Keyboard shortcuts", CG_HELP, NEEDS_NONE, cmd_shortcuts },
    { "About lw-gh-gui", CG_HELP, NEEDS_NONE, cmd_about },
};

// The first key of a command is the one the menus show.
const Hotkey g_hotkeys[] = {
    { ImGuiMod_Ctrl | ImGuiKey_N, CMD_NEW_REPO, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_O, CMD_ADD_REPO, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_O, CMD_CLONE_REPO, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_Comma, CMD_OPTIONS, HK_IN_TEXT },
    { ImGuiMod_Alt | ImGuiKey_F4, CMD_EXIT, HK_MENU_ONLY },

    { ImGuiMod_Ctrl | ImGuiKey_F, CMD_FIND, HK_IN_TEXT },

    { ImGuiMod_Ctrl | ImGuiKey_1, CMD_SHOW_CHANGES, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_2, CMD_SHOW_HISTORY, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_T, CMD_REPO_LIST, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_B, CMD_BRANCH_LIST, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_G, CMD_GO_TO_SUMMARY, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_H, CMD_SHOW_STASH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_Equal, CMD_ZOOM_IN, HK_IN_TEXT | HK_REPEAT },
    { ImGuiMod_Ctrl | ImGuiKey_KeypadAdd, CMD_ZOOM_IN, HK_IN_TEXT | HK_REPEAT },
    { ImGuiMod_Ctrl | ImGuiKey_Minus, CMD_ZOOM_OUT, HK_IN_TEXT | HK_REPEAT },
    { ImGuiMod_Ctrl | ImGuiKey_KeypadSubtract, CMD_ZOOM_OUT, HK_IN_TEXT | HK_REPEAT },
    { ImGuiMod_Ctrl | ImGuiKey_0, CMD_ZOOM_RESET, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_Keypad0, CMD_ZOOM_RESET, HK_IN_TEXT },
    { ImGuiKey_F5, CMD_REFRESH, HK_IN_TEXT },

    { ImGuiMod_Ctrl | ImGuiKey_P, CMD_PUSH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, CMD_PULL, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_T, CMD_FETCH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_Backspace, CMD_REMOVE_REPO, 0 },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G, CMD_VIEW_ON_GITHUB, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_GraveAccent, CMD_OPEN_SHELL, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_F, CMD_SHOW_IN_EXPLORER, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_A, CMD_OPEN_EDITOR, HK_IN_TEXT },

    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_N, CMD_NEW_BRANCH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_R, CMD_RENAME_BRANCH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_D, CMD_DELETE_BRANCH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Backspace, CMD_DISCARD_ALL, 0 },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, CMD_STASH_ALL, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_U, CMD_UPDATE_FROM_DEFAULT, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_B, CMD_COMPARE_BRANCH, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_M, CMD_MERGE_INTO_CURRENT, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_H, CMD_SQUASH_MERGE, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_E, CMD_REBASE_CURRENT, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_C, CMD_COMPARE_ON_GITHUB, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_R, CMD_CREATE_PR, HK_IN_TEXT },

    { ImGuiMod_Ctrl | ImGuiKey_Enter, CMD_COMMIT, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_KeypadEnter, CMD_COMMIT, HK_IN_TEXT },

    { ImGuiKey_F1, CMD_SHORTCUTS, HK_IN_TEXT },
    { ImGuiMod_Ctrl | ImGuiKey_Slash, CMD_SHORTCUTS, HK_IN_TEXT },
};
const u32 g_hotkey_count = ARRAY_COUNT(g_hotkeys);

const char* cmd_group_name(u8 group) {
    static const char* const names[CG_COUNT] = { "File", "Edit", "View", "Repository", "Branch", "Changes", "Help" };
    return group < CG_COUNT ? names[group] : "?";
}

static const char* key_name(ImGuiKey key) {
    switch (key) {
        case ImGuiKey_LeftArrow: return "Left";
        case ImGuiKey_RightArrow: return "Right";
        case ImGuiKey_UpArrow: return "Up";
        case ImGuiKey_DownArrow: return "Down";
        case ImGuiKey_Escape: return "Esc";
        case ImGuiKey_Equal: return "=";
        case ImGuiKey_Minus: return "-";
        case ImGuiKey_Comma: return ",";
        case ImGuiKey_Slash: return "/";
        case ImGuiKey_GraveAccent: return "`";
        case ImGuiKey_KeypadAdd: return "Num+";
        case ImGuiKey_KeypadSubtract: return "Num-";
        case ImGuiKey_Keypad0: return "Num0";
        case ImGuiKey_KeypadEnter: return "NumEnter";
        default: return ImGui::GetKeyName(key);
    }
}

const char* chord_name(int chord, char* buf, u32 cap) {
    snprintf(buf, cap, "%s%s%s%s", (chord & ImGuiMod_Ctrl) ? "Ctrl+" : "", (chord & ImGuiMod_Shift) ? "Shift+" : "",
             (chord & ImGuiMod_Alt) ? "Alt+" : "", key_name((ImGuiKey)(chord & ~ImGuiMod_Mask_)));
    return buf;
}

int chord_parse(const char* text) {
    int mods = 0;
    for (;;) {
        if (!_strnicmp(text, "Ctrl+", 5)) { mods |= ImGuiMod_Ctrl; text += 5; }
        else if (!_strnicmp(text, "Shift+", 6)) { mods |= ImGuiMod_Shift; text += 6; }
        else if (!_strnicmp(text, "Alt+", 4)) { mods |= ImGuiMod_Alt; text += 4; }
        else break;
    }
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        const char* name = key_name((ImGuiKey)k);
        if (name && !_stricmp(name, text)) return mods | k;
    }
    return 0;
}

const char* cmd_keys(u8 cmd, char* buf, u32 cap) {
    if (cap) buf[0] = 0;
    for (u32 i = 0; i < g_hotkey_count; ++i)
        if (g_hotkeys[i].cmd == cmd) return chord_name(g_hotkeys[i].chord, buf, cap);
    return buf;
}

void hotkeys_dispatch() {
    if (ImGui::GetTopMostPopupModal()) return;      // dialogs own the keyboard
    const bool typing = ImGui::GetIO().WantTextInput;
    for (u32 i = 0; i < g_hotkey_count; ++i) {
        const Hotkey& hk = g_hotkeys[i];
        if (hk.flags & HK_MENU_ONLY) continue;
        if (typing && !(hk.flags & HK_IN_TEXT)) continue;
        if (!ImGui::IsKeyChordPressed(hk.chord, (hk.flags & HK_REPEAT) ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None)) continue;
        cmd_run(hk.cmd);
    }
}
