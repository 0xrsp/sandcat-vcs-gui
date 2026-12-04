#pragma once
// Scripted GUI input for end-to-end tests and screenshots (docs/DESIGN.md §8): `--script "<steps>"` or
// `--script-file <path>` runs steps between frames while real input is ignored.
//
// Steps are separated by ';' or new lines (script files: '#' starts a comment line); spaces around a step are
// dropped and "%XX" (hex) in a step is that byte ("%3B" = ';', "%0A" = new line, "%25" = '%').
//   Ctrl+Enter, Down, Space, key:<chord>    press + release a key chord (hotkeys.h names)
//   type:<text>                             characters into the focused text field
//   click:<label>                           activate the item with that label (button, menu item, radio, tab, list
//                                           row, text field ...); "<prefix>*" matches a prefix, "##id" a bare id.
//                                           Waits until it is drawn (and enabled); inside a modal only its items.
//   hover:<label>                           move the mouse onto that item (tooltips: then wait:<ms>)
//   act:<name>[:<arg>]                      a named dev action registered by a view (dev_script_actions.cpp)
//   open:<name>                             views_dev_open (views.h names) once the repository is ready
//   view:<steps>                            History tab --view steps ("history,row:0,menu")
//   wait:idle | wait:<ms>                   no task / refresh running for a moment | a fixed time
//   until:<cond> | expect:<cond>            wait for / check a state condition: key=value, key!=value, key~part,
//                                           key!~part (lists: any element; keys as in the state:<file> JSON)
//   state:<file.json> | shot:<file.png>     dump the UI + snapshot state | PNG of the window
//   echo:<text> | exit                      a line on stderr | quit now (exit code 0)
// Exit codes: 0 ok, 2 a step failed / an expectation was not met, 3 timeout (--script-timeout <ms>, default 60000).
// Messages go to stderr (a pipe when a test runs the GUI).
#include "core/types.h"

// ---- shell (main_gui.cpp) ----
// Parses the steps (after the ImGui context exists). False with a message on a syntax error.
bool dev_script_load(const char* text, u32 timeout_ms, char* err, u32 cap);
void dev_script_start();                // after ui_init: item hooks on, clipboard kept in-process
bool dev_script_running();              // steps left: ignore real input, draw every frame
void dev_script_before_frame();         // between frames, before NewFrame: release / inject input, run steps
const wchar_t* dev_script_take_shot();  // a shot:<png> step wants a capture after this frame's Present
bool dev_script_quit();                 // exit / failure / timeout: leave the frame loop
int dev_script_exit_code();
void dev_script_log(const char* fmt, ...);  // a line on stderr

// ---- hooks in widgets (one line each; nothing happens unless a script runs) ----
extern bool g_dev_script_on;
void dev_item_label_set(const char* label);
void dev_note_banner_set(const char* text);
void dev_note_dialog_set(const char* title);
void dev_note_error_set(const char* title, const char* message);
// The next item gets this label for click:<label> (custom widgets drawn with InvisibleButton("##id")).
inline void dev_item_label(const char* label) { if (g_dev_script_on) dev_item_label_set(label); }
inline void dev_note_banner(const char* text) { if (g_dev_script_on) dev_note_banner_set(text); }     // ui_banner
inline void dev_note_dialog(const char* title) { if (g_dev_script_on) dev_note_dialog_set(title); }  // ui_modal_begin
inline void dev_note_error(const char* title, const char* message) { if (g_dev_script_on) dev_note_error_set(title, message); }

// ---- named actions (act:<name>[:<arg>]) ----
// Called once per frame until it returns DEV_DONE (or DEV_FAIL with a message from dev_fail); DEV_PENDING waits for
// data (a diff loading, a row appearing) under the script's timeout.
enum DevResult : u8 { DEV_DONE, DEV_PENDING, DEV_FAIL };
typedef u8 (*DevActionFn)(const char* arg);     // arg: "" when none
void dev_action_register(const char* name, DevActionFn fn);
u8 dev_fail(const char* fmt, ...);              // records the failure message, returns DEV_FAIL
struct DevActionAutoReg {
    DevActionAutoReg(const char* name, DevActionFn fn) { dev_action_register(name, fn); }
};
// DEV_ACTION(act_select, "changes.select") { ... return DEV_DONE; }
#define DEV_ACTION(fn_name, name)                                       \
    static u8 fn_name(const char* arg);                                 \
    static DevActionAutoReg fn_name##_auto(name, fn_name);              \
    static u8 fn_name(const char* arg)
