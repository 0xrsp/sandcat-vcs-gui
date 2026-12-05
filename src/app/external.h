#pragma once
// Launching other programs for the user (detached, core/proc.h proc_spawn): editor, terminal, Explorer, browser.
// Command lines from the settings are split into arguments (Windows rules) and "{path}" is substituted inside each
// argument, so a path is never re-parsed as part of a command string.
#include "core/err.h"

// Settings editor command ("{path}" = the file / folder; appended when absent), else VS Code when installed (`code`
// on PATH -> its Code.exe), else the default program for folders and plain documents / images (core/pathsafe.h
// path_plain_document) and System32 Notepad for anything else.
// Templates whose program re-parses its command line (cmd, powershell, wt, bash, ...) are refused for paths with
// characters it would act on (core/pathsafe.h path_ok_for_program).
bool ext_open_in_editor(const char* path, Err* err);
// Settings shell command ("{path}" = the folder), else Windows Terminal (`wt -d .` in the folder: wt splits arguments
// on ';'), else cmd.exe in a new console with NoDefaultCurrentDirectoryInExePath=1 (no programs from the folder).
bool ext_open_shell(const char* dir, Err* err);
// Explorer with the file selected (a folder: opened).
bool ext_show_in_explorer(const char* path, Err* err);
// The shell's default program for a file (a folder: Explorer). Refuses types that would run (programs, scripts,
// shortcuts: core/pathsafe.h path_opens_as_program).
bool ext_open_default(const char* path, Err* err);
// http(s) URLs only (core/pathsafe.h url_web_safe).
bool ext_open_url(const char* url, Err* err);
// Every path above must be absolute and plain (core/pathsafe.h path_abs_safe: no "..", streams, device names).
// Splits `cmdline` into arguments and substitutes {path}; out[0] = the program. `append_path`: add `path` as the last
// argument when no argument mentions {path}. Returns the count (0 = empty / too long). The strings live in `buf`.
u32 ext_split_command(const char* cmdline, const char* path, bool append_path, char* buf, u32 buf_cap, const char** out,
                      u32 out_cap);
// What the editor / shell launch would run (Options dialog): "C:\...\Code.exe", "wt", "(default app)" ...
void ext_editor_describe(char* out, u32 cap);
void ext_shell_describe(char* out, u32 cap);
