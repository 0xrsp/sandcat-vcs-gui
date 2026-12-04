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
// (programs, scripts, shortcuts, installers, macro documents, ...), no extension, or a name ending in '.' / ' '.
bool path_opens_as_program(const char* path);
// An http(s) URL safe to give to the shell / browser: "http://" or "https://" + a host, printable ASCII only,
// without spaces, quotes, '<', '>', '\', '^', '`', '{', '|', '}' (what a browser's command line could split on).
bool url_web_safe(const char* url);
