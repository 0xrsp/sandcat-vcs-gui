#pragma once
// Line selections over a DiffFile and the patches built from them (docs/DESIGN.md §6.4, GitHub Desktop's partial
// commit model). Only DL_ADD / DL_DEL lines are selectable.
//   stage patch:   applied with `git apply --cached --recount` to an index equal to HEAD, stages exactly the
//                  selected changes (git/index.h git_index_apply_patch, git_index_prepare_commit).
//   discard patch: applied with `git apply -R` to the working tree, removes exactly the selected changes and keeps
//                  the rest (git/index.h git_discard_lines).
// Pure functions: no git process runs here.
#include "git/diff.h"

struct DiffSelection {
    Vec<u64> bits;              // one bit per DiffFile.lines entry
    u32 line_count;             // DiffFile.lines.count it was made for
};

enum DiffSelState : u8 { DSS_NONE, DSS_PARTIAL, DSS_ALL };

// (Re)initializes for f with every change line selected (all = true) or none.
bool diff_sel_init(DiffSelection* s, const DiffFile* f, bool all);
void diff_sel_free(DiffSelection* s);
void diff_sel_set_all(DiffSelection* s, const DiffFile* f, bool on);
bool diff_sel_get(const DiffSelection* s, u32 line);
void diff_sel_set(DiffSelection* s, const DiffFile* f, u32 line, bool on);     // ignored for non-change lines
void diff_sel_toggle_line(DiffSelection* s, const DiffFile* f, u32 line);
// Lines first..last (inclusive, any order) set to on (drag selection in the gutter).
void diff_sel_set_range(DiffSelection* s, const DiffFile* f, u32 first, u32 last, bool on);
// Hunk fully selected -> none of it, else all of it.
void diff_sel_toggle_hunk(DiffSelection* s, const DiffFile* f, u32 hunk);
u32 diff_sel_count(const DiffSelection* s, const DiffFile* f);       // selected change lines
u32 diff_sel_selectable(const DiffFile* f);                           // change lines
// ALL also for a file without change lines (mode-only, binary, empty new file): those are all-or-nothing.
DiffSelState diff_sel_state(const DiffSelection* s, const DiffFile* f);
DiffSelState diff_sel_hunk_state(const DiffSelection* s, const DiffFile* f, u32 hunk);

// Patch text (unified diff with a `diff --git` header) into out (cleared first; NUL-terminated, count excludes the
// NUL). out->count == 0 when nothing is selected (nothing to apply). False on a file without lines (binary,
// too_large) or an unusable selection.
bool patch_build_stage(const DiffFile* f, const DiffSelection* s, Vec<char>* out, Err* err);
bool patch_build_discard(const DiffFile* f, const DiffSelection* s, Vec<char>* out, Err* err);
// Appends a path to a patch header the way git prints it: C-quoted when it has spaces, quotes, backslashes or
// control characters ("a/" / "b/" prefix inside the quotes).
void patch_put_path(Vec<char>* out, const char* prefix, const char* path);
