#pragma once
// Shared by the workstream H views: toolbar.cpp (pickers, sync button), dialogs_repo.cpp (add / create / remove /
// alias / welcome), dialog_clone.cpp, dialog_publish.cpp, dialog_repo_settings.cpp, dialogs_branch.cpp and
// github_ui.cpp. Each file owns its dialogs' state; the others open them through these functions. The work itself is
// in toolbar_logic.h / github_logic.h (no ImGui).
#include "app/repo.h"
#include "app/toolbar_logic.h"

// ---- toolbar.cpp ----
void toolbar_dialogs();                         // diverged pull, rejected push, force push confirmation
void toolbar_repo_meta_reload();                // the repository list or an origin changed: regroup the picker
void sync_start(u8 op, u8 pull_mode);           // TbSyncOp on the current repository (with its prompts / errors)
bool sync_busy();
// Credentials for a URL, copied for a worker (empty: the user's own git setup).
void tbui_net_for_url(const char* url, TbNet* out);
const char* tbui_main_remote(const RepoSnap* s);    // the upstream's remote, else "origin", else the first, else ""
// A failed network / git task: GF_AUTH on a GitHub host -> the sign-in suggestion, else the error dialog.
void tbui_show_failure(const char* title, u8 fail, const char* message, const char* url, const char* command);

// ---- dialogs_repo.cpp ----
void add_dialog_open(const char* path);         // "Add local repository" (path may be null)
void create_dialog_open(const char* parent, const char* name);
void remove_dialog_open(u32 index);             // settings index
void alias_dialog_open(u32 index);
void repo_select_path(const char* path);        // add to the list (if missing) and select

// ---- dialog_clone.cpp ----
enum CloneTab : u8 { CLONE_TAB_GITHUB, CLONE_TAB_URL };
void clone_dialog_open(u8 tab, const char* url);
void clone_dialog_draw();
void clone_dev_run(const char* url);            // dev: open the URL tab and start cloning right away
void clone_dialog_host(const char* host);       // the GitHub host whose repositories the list shows (github.com default)

// ---- dialog_publish.cpp ----
void publish_dialog_open();
void publish_dialog_draw();
void publish_dialog_host(const char* host);     // the GitHub host to create the repository on (github.com default)

// ---- dialog_repo_settings.cpp ----
enum RepoSettingsPage : u8 { RSP_REMOTE, RSP_FORK, RSP_IGNORE, RSP_IDENTITY, RSP_COUNT };
void repo_settings_open(u8 page);
void repo_settings_draw();

// ---- dialogs_branch.cpp ----
void branch_switch(const char* name, bool remote_only);     // asks what to do with uncommitted changes first
void branch_new_open(const char* start);        // start null = current branch
void branch_rename_open(const char* name);
void branch_delete_open(const char* name);
void branch_merge_open(u8 op, const char* preselect);       // TBB_MERGE / TBB_SQUASH / TBB_REBASE

// ---- github_ui.cpp ----
void github_sign_in_open(const char* host);     // explains, then runs gh auth login in its console
void github_auth_failed(const char* host, const char* message);
void fork_dialog_open();                        // "How are you planning to use this fork?"
// "GitHub host" combo (github.com + the Enterprise hosts gh is signed in to); nothing is drawn with only github.com
// (an unknown *host falls back to it); `label` (may be null) is a form label above it. True when another host was
// picked.
bool github_host_combo(const char* id, const char* label, char* host, u32 cap);

// ---- dev (layout.cpp: --open <name>) ----
bool toolbar_dev_open(const char* name);
bool repo_dev_open(const char* name);
bool branch_dev_open(const char* name);
bool github_dev_open(const char* name);
