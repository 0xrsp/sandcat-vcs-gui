#pragma once
// Helpers shared by the diff / index / commit CLI commands (cmd_diff.cpp).
#include "git/patch.h"

// HEAD-vs-working-tree diff of one file; untracked files (not in the index nor HEAD) via the --no-index runner.
bool cli_worktree_diff(const char* repo, const char* path, const char* old_path, const DiffOpts* o, DiffFile* out,
                       Err* err);
// Whether path exists in HEAD / in the index.
bool cli_in_head(const char* repo, const char* path);
bool cli_in_index(const char* repo, const char* path);
// Selects lines from a spec like "3,5-9": DiffFile line indices, or with by_numbers file line numbers ('+' lines by
// their new number, '-' lines by their old number). False on a malformed spec.
bool cli_select_spec(DiffSelection* s, const DiffFile* f, const char* spec, bool by_numbers);
void cli_print_diff(const DiffFile* f);
