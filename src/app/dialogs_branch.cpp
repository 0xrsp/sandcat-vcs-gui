// Branch dialogs: new / rename / delete, merge / squash / rebase, update from default (Phase 2 H owns this file).
#include "app/app.h"
#include "app/views.h"

void branch_dialogs() {}
void cmd_new_branch() { app_todo("New branch"); }
void cmd_rename_branch() { app_todo("Rename branch"); }
void cmd_delete_branch() { app_todo("Delete branch"); }
void cmd_update_from_default() { app_todo("Update from the default branch"); }
void cmd_merge_into_current() { app_todo("Merge into the current branch"); }
void cmd_squash_merge() { app_todo("Squash and merge"); }
void cmd_rebase_current() { app_todo("Rebase the current branch"); }
