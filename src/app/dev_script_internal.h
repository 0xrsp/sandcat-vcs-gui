#pragma once
// Shared by the dev script files: dev_script.cpp (steps, input, item hooks) and dev_script_state.cpp (state dump,
// conditions). Not for the views (they use dev_script.h).
#include "core/types.h"

// What the last complete frame showed (dev_script.cpp).
u32 dev_banner_count();
const char* dev_banner(u32 i);
u32 dev_dialog_count();
const char* dev_dialog(u32 i);          // modal titles, outermost first
u32 dev_error_count();                  // every error dialog of the run ("title: message")
const char* dev_error(u32 i);
u32 dev_item_count();
const char* dev_item_label_at(u32 i);   // null: an item without a label
u32 dev_step_index();

// State (dev_script_state.cpp).
enum DevStateCheck : u8 { DEV_STATE_FALSE, DEV_STATE_TRUE, DEV_STATE_BAD };
// "key=value", "key!=value", "key~part", "key!~part"; msg = the actual value(s) or why the condition is malformed.
u8 dev_state_check(const char* cond, char* msg, u32 cap);
bool dev_state_write(const char* path, char* err, u32 cap);    // JSON file (UTF-8 path)
void dev_state_log();                   // the state JSON on stderr (after a failure)
