#pragma once
// Checks for untrusted names (from a repository, git / gh output, GitHub's API, the settings file) before they reach
// the file system, the shell or the browser. docs/SECURITY.md lists where each one is used.
#include "core/types.h"

// A repository-relative path (git's '/' separators) that names something inside the working tree on Windows: not
// empty or absolute; no '\', ':' (drives, alternate data streams), control characters or <>"|?*; no empty, "." or
// ".." component; no component ending in '.' or ' ' (Windows drops those: "a.exe." is "a.exe"); no DOS device name
// (CON, NUL, COM1, LPT1.txt, CONIN$, ...); no ".git" / "git~1" component (the repository's own files).
bool path_rel_safe(const char* rel);
// An absolute local path handed to Explorer, an editor or the shell: "X:\..." or "\\server\share\..." (never the
// "\\?\" / "\\.\" device forms), every component after the root by the rules above (minus the ".git" one; "a//b"
// empty components are allowed).
bool path_abs_safe(const char* path);
// True when the shell's default action on the file could run code: AssocIsDangerous types and a fixed list
// (programs, scripts incl. .sh (git-bash), shortcuts, installers, macro-capable / legacy Office documents, ...), a
// "{CLSID}" extension, no extension, or a name ending in '.' / ' '.
bool path_opens_as_program(const char* path);
// A short allowlist of plain document / image types (txt, md, json, yaml, ini, log, png, jpg, pdf, ...) that the
// editor fallback may hand to their default program without the user asking for it; never a path_opens_as_program one.
bool path_plain_document(const char* path);
// False when `program` (argv[0]: a name or path, case-insensitive, ".exe" optional) re-parses its command line as
// shell text (cmd, powershell, pwsh, wsl, bash, sh, zsh, git-bash, wt, conhost) and `path` holds a character that
// text could act on: & | < > ^ % ! ; $ ` ' " ( ) { } , @ #, control characters or PowerShell's curly quotes. Windows
// Terminal splits on ';' even inside quotes. Other programs: always true (their argv is taken as is).
bool path_ok_for_program(const char* program, const char* path);
// An http(s) URL safe to give to the shell / browser: "http://" or "https://" + a host, printable ASCII only,
// without spaces, quotes, '<', '>', '\', '^', '`', '{', '|', '}' (what a browser's command line could split on).
bool url_web_safe(const char* url);
