#pragma once
// --demo: fixed sample data (repositories, ~30 changed files with partial selections, a diff with several hunks,
// tabs, long lines, CRLF, no-newline-at-end, binary / too large / 100k-line files) drawn through the real widgets,
// for screenshots and visual checks. Nothing touches git, gh or the settings file.
#include "app/layout.h"

extern const ViewTable g_demo_views;
void demo_init(const char* dialog);     // dialog: --demo-dialog name ("" = none)
void demo_free();
bool demo_command(u8 cmd);              // the demo handles this command (true) instead of the real views
const char* demo_repo_name();
const char* demo_repo_path();
