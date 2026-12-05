#pragma once
// The view functions the fixed layout (layout.cpp, docs/DESIGN.md §6.6) calls every frame, and the command handlers
// the hotkey table (hotkeys.cpp) and menus call. One file per view, so Phase 2 workstreams own separate files:
//
//   view_changes.cpp   (F)  Changes tab: file list, diff, Changes banners, discard / stash commands
//   commit_box.cpp     (F)  commit message box at the bottom of the Changes sidebar, Ctrl+Enter
//   view_conflicts.cpp (F)  content while a merge / rebase has conflicted files
//   view_history.cpp   (G)  History tab: commit list, commit details + diff
//   view_compare.cpp   (G)  compare-to-branch mode of the History tab
//   toolbar.cpp        (H)  sync engine: push / pull / fetch / publish branch / force push, auto fetch (L: no pickers)
//   actionbar.cpp      (L)  the toolbar row (chrome.h)
//   statusbar.cpp      (L)  the status bar (chrome.h)
//   nav.cpp, nav_sections.cpp (L)  the navigation pane: repositories, branches, remotes, tags, stashes (nav.h)
//   dialogs_repo.cpp   (H)  add / create / clone / remove repository, repository settings, the welcome view
//   dialogs_branch.cpp (H)  new / rename / delete branch, merge / squash / rebase, update from default branch
//   dialogs_worktree.cpp    new / remove worktree (the WORKTREES navigation section is in nav_sections.cpp)
//   github_ui.cpp      (H)  CI checks + account chips, GitHub banners, view on GitHub, pull requests
//
// Views draw into the current window region they are given (ImGui::GetContentRegionAvail()); they read the
// repository snapshot (app/repo.h, Phase 1 E step 10) and their own UI state, and start tasks (app/tasks.h) for work.
#include "zc/types.h"
#include "imgui.h"

// ---- toolbar.cpp ----
void cmd_push();                            // Ctrl+P
void cmd_pull();                            // Ctrl+Shift+P
void cmd_fetch();                           // Ctrl+Shift+T
void cmd_force_push();                      // confirmation, then push --force-with-lease

// ---- nav_sections.cpp ----
void cmd_show_repo_list();                  // Ctrl+T: the navigation filter on the repositories
void cmd_show_branch_list();                // Ctrl+B: ... on the branches
void cmd_pop_stash();                       // our stash of this branch, else stash@{0}

// ---- github_ui.cpp ----
void github_banners();                      // gh missing / not signed in, ... (banner strip)
void github_dialogs();                      // its popups / dialogs, once per frame
void github_refresh();                      // F5: CI checks (also finished ones) and the pull request load again
void cmd_view_on_github();                  // Ctrl+Shift+G
void cmd_create_pr();                       // Ctrl+R
void cmd_compare_on_github();               // Ctrl+Shift+C

// ---- dialogs_repo.cpp ----
void repo_welcome_view();                   // no repository selected: clone / create / add (compact)
bool repo_unavailable();                    // the selected repository is missing / not a repository
void repo_unavailable_view();               // ... the whole body then: Locate / Remove
void repo_dialogs();                        // its dialogs, once per frame
void cmd_new_repo();                        // Ctrl+N
void cmd_add_repo();                        // Ctrl+O
void cmd_clone_repo();                      // Ctrl+Shift+O
void cmd_remove_repo();                     // Ctrl+Backspace
void cmd_repo_settings();
void repo_identity_open();                  // repository settings on its "Git identity" page (missing identity banner)
void repo_add_paths(const char* const* paths, u32 count);  // folders dropped on the window (UTF-8)

// ---- dialogs_branch.cpp ----
void branch_dialogs();                      // its dialogs, once per frame
void cmd_new_branch();                      // Ctrl+Shift+N
void cmd_rename_branch();                   // Ctrl+Shift+R
void cmd_delete_branch();                   // Ctrl+Shift+D
void cmd_update_from_default();             // Ctrl+Shift+U
void cmd_merge_into_current();              // Ctrl+Shift+M
void cmd_squash_merge();                    // Ctrl+Shift+H
void cmd_rebase_current();                  // Ctrl+Shift+E

// ---- view_changes.cpp ----
u32 changes_count();                        // number on the Changes tab
void changes_sidebar();                     // file list above the commit box
void changes_content();                     // diff of the selected file / "No local changes"
void changes_banners();                     // merge / rebase in progress, stashed changes, undo last commit, ...
void changes_dialogs();
void cmd_discard_all();                     // Ctrl+Shift+Backspace
void cmd_stash_all();                       // Ctrl+Shift+S
void cmd_show_stash();                      // Ctrl+H

// ---- commit_box.cpp ----
f32 commit_box_height();                    // reserved at the bottom of the Changes sidebar
void commit_box();                          // summary, description, commit button
void cmd_commit();                          // Ctrl+Enter
void commit_box_amend();                    // History "Amend commit": Changes tab, amend on, HEAD's message loaded
void commit_box_prefill_squash();           // after a staged squash merge: git's SQUASH_MSG into an empty box

// ---- view_conflicts.cpp ----
bool conflicts_active();                    // the content shows the conflicts view instead of a diff
void conflicts_content();

// ---- view_history.cpp ----
void history_sidebar();
void history_content();
void history_dialogs();                     // its dialogs (history_actions.cpp), once per frame
void history_stash_view(u32 index, const char* stash_sha);  // a content pane: stash@{index} as a commit (files + diffs)
void history_dev_view(const char* spec);    // --view <steps> (dev / screenshots), see view_history.cpp
bool history_dev_pending();                 // --view steps not applied yet (dev_script.cpp view:<steps>)

// ---- view_compare.cpp ----
bool compare_active();                      // History tab in compare mode
void compare_sidebar();
void compare_content();
void cmd_compare_branch();                  // Ctrl+Shift+B

// ---- ui.cpp (general commands) ----
void cmd_options();
void cmd_exit();
void cmd_find();
void cmd_show_changes();
void cmd_show_history();
void cmd_go_to_summary();
void cmd_toggle_split();
void cmd_toggle_whitespace();
void cmd_zoom_in();
void cmd_zoom_out();
void cmd_zoom_reset();
void cmd_refresh();
void cmd_open_shell();
void cmd_show_in_explorer();
void cmd_open_editor();
void cmd_shortcuts();
void cmd_check_updates();
void cmd_about();

// ---- options_ui.cpp ----
void options_open();
void options_draw();

// ---- layout.cpp (dev) ----
// --open <name>: opens a dialog / popup once the repository is ready, for screenshots. Names: repo-list / branch-list
// (the navigation filter on that section), nav-menu:<section>/<key> (a navigation row's context menu, e.g.
// nav-menu:branches/main), nav-stash:<n> (stash@{n} in the right pane), sync-progress, sync-menu, diverged, rejected,
// force-push, add[:<path>], create, remove, alias, clone, clone-url[:<url>], publish, settings, settings-fork,
// settings-ignore, settings-identity, new-branch, rename-branch, delete-branch, merge, squash, rebase, switch-changes,
// force-delete, signin, signin-done, auth-failed, fork, checks, publish-first, worktree-new[:<from>],
// worktree-remove:<path>, worktree-force:<path>.
void views_dev_open(const char* name);
bool views_dev_open_pending();              // not opened yet (dev_script.cpp open:<name>)
