#pragma once
// Shared by the toolbar / repository / branch / GitHub views: toolbar.cpp (sync engine), actionbar.cpp (the toolbar
// row), nav_sections.cpp (navigation pane), dialogs_repo.cpp (add / create / remove / alias / welcome),
// dialog_clone.cpp, dialog_publish.cpp, dialog_repo_settings.cpp, dialogs_branch.cpp and github_ui.cpp. Each file owns
// its dialogs' state; the others open them through these functions. The work itself is in toolbar_logic.h /
// github_logic.h / nav_logic.h (no ImGui).
#include "app/repo.h"
#include "app/tasks.h"
#include "app/toolbar_logic.h"

// ---- toolbar.cpp ----
void toolbar_dialogs();                         // diverged pull, rejected push, force push confirmation
void sync_start(u8 op, u8 pull_mode);           // TbSyncOp on the current repository (with its prompts / errors)
// Push / publish (TBO_PUSH / TBO_PUBLISH_BRANCH) a local branch that may not be the current one (navigation pane).
bool sync_start_branch(u8 op, const char* branch);
bool sync_fetch_remote(const char* remote);     // fetch one remote (--prune)
bool sync_busy();                               // a sync of the current repository runs
// The running sync of the current repository: its task info and TbSyncOp; false when none.
bool sync_progress(TaskInfo* info, u8* op);
void sync_cancel();
void sync_force_push_ask();                     // confirmation (unless turned off), then push --force-with-lease
void sync_auto_fetch();                         // every frame: starts the background fetch when due
TbSync toolbar_sync_state(const RepoSnap* s);   // what the sync buttons offer

// ---- nav_sections.cpp ----
void toolbar_repo_meta_reload();                // the repository list or an origin changed: regroup the repositories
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
// "" when a new folder can go at `dest` (missing, or an empty folder), else why not (cached per path).
const char* tbui_dest_problem(const char* dest);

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
// Branch name input with Desktop's live cleanup note and the "already exists" check (a name equal to `except` is
// refused too); out = the name that will be used ("" = none). True when usable. Focused when its window appears.
bool branch_name_field(const char* id, char* buf, u32 cap, char* out, u32 out_cap, const char* except);

// ---- dialogs_worktree.cpp ----
// "New worktree": `from` = a local branch (checked out there when it is free, else the base of a new branch), a
// remote branch / tag / commit (the base of a new branch), or null (a new branch from HEAD).
void worktree_new_open(const char* from);
void worktree_remove_open(const char* path);    // confirmation; changes in it ask again before forcing
void worktree_run(u8 op, const char* path);     // NAV_WT_PRUNE / NAV_WT_LOCK / NAV_WT_UNLOCK (nav_logic.h), no dialog
void worktree_open_path(const char* path);      // open another worktree as the current repository (added to the list)
void worktree_dialogs();                        // once per frame

// ---- github_ui.cpp ----
void github_sign_in_open(const char* host);     // explains, then runs gh auth login in its console
void github_auth_failed(const char* host, const char* message);
void fork_dialog_open(const char* repo);        // "How are you planning to use this fork?" (bound to `repo`)
// "GitHub host" combo (github.com + the Enterprise hosts gh is signed in to); nothing is drawn with only github.com
// (an unknown *host falls back to it); `label` (may be null) is a form label above it. True when another host was
// picked.
bool github_host_combo(const char* id, const char* label, char* host, u32 cap);
// Every frame (toolbar row): starts / schedules the checks and pull request loads of the current branch.
void github_poll_frame();
u64 github_pr_number();                         // the branch's open pull request, 0 = none (or not loaded)
// The CI checks chip of the toolbar row at the cursor, `h` tall; returns its width (0 = nothing to show). Width
// needed without drawing: measure = true.
f32 github_checks_chip(f32 h, bool measure);
// The gh account chip: "@login" / "Sign in" / "gh missing" (click: sign in / download). Returns its width.
f32 github_account_chip(f32 h, bool measure);
// Status bar: the gh state as a short text + whether it needs attention (missing / not signed in).
const char* github_status_text(char* buf, u32 cap, bool* attention);

// ---- dev (layout.cpp: --open <name>) ----
bool actionbar_dev_open(const char* name);
bool toolbar_dev_open(const char* name);
bool repo_dev_open(const char* name);
bool branch_dev_open(const char* name);
bool worktree_dev_open(const char* name);
bool github_dev_open(const char* name);
