#pragma once
// Checks before handing a repository path to another program (app/external.cpp, docs/SECURITY.md "Opening repository
// files", "Editor / terminal templates"). Built on zc/pathsafe.h; these are this app's stricter rules from the second
// security review, on top of the library's.
#include "zc/pathsafe.h"

// True when the shell's default action on the file could run code: zc's path_opens_as_program (AssocIsDangerous, a
// fixed list of programs / scripts / shortcuts / installers / macro documents, no extension, a name ending in '.' /
// ' ') plus types whose handler runs code although AssocIsDangerous says no: .sh (git-bash) and other shells, Python
// launchers, AutoHotkey / AutoIt, Windows Sandbox configs, Office add-ins, the legacy Office formats, Office web
// queries / SYLK, OneNote, and "name.{CLSID}".
bool path_would_run(const char* path);
// A short allowlist of plain document / image types (txt, md, json, yaml, ini, log, png, jpg, pdf, ...) that the
// editor fallback may hand to their default program without the user asking for it; never a path_would_run one.
bool path_plain_document(const char* path);
// False when `program` (argv[0]: a name or path, case-insensitive, ".exe" optional) re-parses its command line as
// shell text (cmd, powershell, pwsh, wsl, bash, sh, zsh, git-bash, wt, conhost) and `path` holds a character that
// text could act on: & | < > ^ % ! ; $ ` ' " ( ) { } , @ #, control characters or PowerShell's curly quotes. Windows
// Terminal splits on ';' even inside quotes. Other programs: always true (their argv is taken as is).
bool path_ok_for_program(const char* program, const char* path);
