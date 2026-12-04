#pragma once
// Shared state of the Changes views (Phase 2 F): view_changes.cpp (list + diff), commit_box.cpp, view_conflicts.cpp,
// changes_dialogs.cpp (confirmations, identity prompt, task plumbing) and changes_stash.cpp (stashed changes entry).
#include "app/changes_logic.h"
#include "app/repo.h"
#include "app/tasks.h"
#include "app/theme.h"
#include <math.h>

// Widths of theme_button / theme_tool_button (their paddings in theme.cpp), for right-aligned button rows.
inline f32 chg_button_w(const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + 28.0f * theme_scale(); }
inline f32 chg_tool_button_w(const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + 2.0f * floorf(8.0f * theme_scale()); }

// ---- view_changes.cpp ----
ChgSet* changes_set();                      // synced with the current snapshot (null without one)
void changes_sync();                        // follow the snapshot now (before reading changes_set in a frame)
void changes_select_path(const char* path); // select a row by path (conflicts view, after actions)
void changes_reload_partial();              // re-diff every partially selected file (after a stale commit)
void changes_after_commit();                // what is left after a commit starts fully included again
i32 changes_selected();                     // focused row (index into changes_set()->files), -1 = none
// The user picked a non-conflicted file (or the stash) while conflicts are shown: the content shows that instead.
bool changes_file_picked();
void changes_file_picked_clear();

// ---- commit_box.cpp ----
void commit_box_set_message(const char* message);   // undo: the message goes back into the box
bool commit_box_busy();
void commit_retry();                        // after the identity was set
// Last commit made here (for the undo banner): sha + summary; "" when none.
const char* commit_last_sha();
const char* commit_last_summary();
void commit_forget_last();
void commit_box_dev(bool coauthors, const char* summary);  // dev hook (scripted screenshots)

// ---- changes_dialogs.cpp ----
// Confirm (g_settings.confirm_discard) and discard whole files of the store: the marked rows, or row `index`.
void discard_files_ask(const u32* indices, u32 count);
void discard_all_ask();
// Discard the given lines of file `index` (a selection over its loaded diff).
void discard_lines_ask(u32 index, const DiffSelection* lines, const char* what);
void discard_refused_dev(u32 index);        // dev: the "can't be recycled, delete permanently?" prompt for row `index`
void ignore_files(const char* const* paths, u32 count, bool by_extension);
void identity_prompt_open(bool retry_commit);
void open_default_program(const char* path);    // refuses programs / scripts (they would run)
void undo_last_commit();
void changes_dialogs_draw();
// Shows a failed task's message (nothing for cancelled tasks).
void changes_task_error(const char* title, const TaskCtx* t, const char* command);

// ---- changes_stash.cpp ----
bool stash_view_active();                   // the content shows our stash instead of a diff
void stash_view_set(bool on);
void stash_entry(f32 width);                // the "Stashed changes" row at the bottom of the list
f32 stash_entry_height();                   // 0 without our stash
void stash_content();
void stash_restore();
void stash_discard_ask();
void stash_all();                           // cmd_stash_all (asks to overwrite our existing stash)
void stash_dialogs_draw();

// ---- view_conflicts.cpp ----
// An operation is in progress or files are unmerged: the conflicts view's Continue commits, so the commit box and the
// include checkboxes are hidden.
bool conflicts_resolving();
// The in-progress operation / conflicts banner (buttons continue / abort / resolve).
void conflicts_banner();
void conflicts_show();                      // the content shows the conflicts view again
void conflicts_dialogs_draw();              // abort confirmation
void conflicts_abort_ask();
