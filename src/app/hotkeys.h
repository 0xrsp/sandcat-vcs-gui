#pragma once
// Commands and keyboard shortcuts: one static table of commands (menu text, menu group, handler from views.h) and
// one of key chords (GitHub Desktop's keys). ui.cpp dispatches the chords every frame; the menus and the
// Help > Keyboard shortcuts window print the keys from the same table.
#include "core/types.h"

enum Cmd : u8 {
    // File
    CMD_NEW_REPO, CMD_ADD_REPO, CMD_CLONE_REPO, CMD_OPTIONS, CMD_EXIT,
    // Edit
    CMD_FIND,
    // View
    CMD_SHOW_CHANGES, CMD_SHOW_HISTORY, CMD_REPO_LIST, CMD_BRANCH_LIST, CMD_GO_TO_SUMMARY, CMD_SHOW_STASH,
    CMD_TOGGLE_SPLIT, CMD_TOGGLE_WHITESPACE, CMD_ZOOM_IN, CMD_ZOOM_OUT, CMD_ZOOM_RESET, CMD_REFRESH,
    // Repository
    CMD_PUSH, CMD_PULL, CMD_FETCH, CMD_FORCE_PUSH, CMD_REMOVE_REPO, CMD_VIEW_ON_GITHUB, CMD_OPEN_SHELL, CMD_SHOW_IN_EXPLORER,
    CMD_OPEN_EDITOR, CMD_REPO_SETTINGS,
    // Branch
    CMD_NEW_BRANCH, CMD_RENAME_BRANCH, CMD_DELETE_BRANCH, CMD_DISCARD_ALL, CMD_STASH_ALL, CMD_POP_STASH, CMD_UPDATE_FROM_DEFAULT,
    CMD_COMPARE_BRANCH, CMD_MERGE_INTO_CURRENT, CMD_SQUASH_MERGE, CMD_REBASE_CURRENT, CMD_COMPARE_ON_GITHUB,
    CMD_CREATE_PR,
    // Changes
    CMD_COMMIT,
    // Help
    CMD_SHORTCUTS, CMD_ABOUT,
    CMD_COUNT
};

enum CmdGroup : u8 { CG_FILE, CG_EDIT, CG_VIEW, CG_REPOSITORY, CG_BRANCH, CG_CHANGES, CG_HELP, CG_COUNT };

enum CmdNeeds : u8 {
    NEEDS_NONE,
    NEEDS_REPO,                 // a repository is selected
};

enum HotkeyFlags : u8 {
    HK_REPEAT = 1,              // fires again while held
    HK_IN_TEXT = 2,             // also while a text box has the keyboard focus
    HK_MENU_ONLY = 4,           // printed in menus only (the window handles it: Alt+F4)
};

struct CmdDesc {
    const char* name;           // menu text
    u8 group;                   // CmdGroup
    u8 needs;                   // CmdNeeds
    void (*run)();              // handler (views.h)
};

struct Hotkey {
    int chord;                  // ImGuiKeyChord: ImGuiMod_* | ImGuiKey_*
    u8 cmd;                     // Cmd
    u8 flags;                   // HotkeyFlags
};

extern const CmdDesc g_cmds[CMD_COUNT];
extern const Hotkey g_hotkeys[];
extern const u32 g_hotkey_count;

const char* cmd_group_name(u8 group);
// "Ctrl+Shift+N", "Ctrl+`", "F5" ...
const char* chord_name(int chord, char* buf, u32 cap);
// Inverse of chord_name (case-insensitive); 0 when not a key.
int chord_parse(const char* text);
// The first key bound to `cmd` (menus), "" when none.
const char* cmd_keys(u8 cmd, char* buf, u32 cap);

bool cmd_enabled(u8 cmd);       // its needs are met (ui.cpp)
void cmd_run(u8 cmd);           // runs the handler when enabled (ui.cpp; demo mode routes some to the demo)
// Every frame (ui.cpp): fires the commands of pressed chords. Skipped while a modal dialog is open.
void hotkeys_dispatch();
