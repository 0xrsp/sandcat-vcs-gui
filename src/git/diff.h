#pragma once
// One file's diff, parsed from `git diff` unified output into flat tables (docs/DESIGN.md §6.4). The GUI's diff view
// renders it; partial staging / discarding builds patches from a line selection over it (git/patch.h).
// Types are fixed here (Phase 0); the functions are implemented in git/diff.cpp.
#include "core/vec.h"

enum DiffLineKind : u8 {
    DL_CONTEXT,         // " text"
    DL_ADD,             // "+text"
    DL_DEL,             // "-text"
    DL_HUNK,            // "@@ -a,b +c,d @@ section" (the whole header in text)
    DL_NO_NEWLINE,      // "\ No newline at end of file" (applies to the previous line)
};

struct DiffLine {
    u8 kind;            // DiffLineKind
    u32 old_no;         // 1-based line number in the old file; 0 for DL_ADD / DL_HUNK / DL_NO_NEWLINE
    u32 new_no;         // 1-based line number in the new file; 0 for DL_DEL / DL_HUNK / DL_NO_NEWLINE
    u32 text;           // offset into DiffFile.text: the line without its +/-/space prefix and without the newline
    u32 len;            // bytes (a trailing '\r' of CRLF files is kept in the text, shown as a marker by the view)
};

struct DiffHunk {
    u32 old_start, old_count;   // from the @@ header
    u32 new_start, new_count;
    u32 first_line;             // index of its DL_HUNK line in DiffFile.lines
    u32 line_count;             // lines including the header line
};

enum DiffFileStatus : u8 {
    DFS_MODIFIED, DFS_ADDED, DFS_DELETED, DFS_RENAMED, DFS_COPIED, DFS_TYPECHANGE, DFS_UNTRACKED, DFS_CONFLICTED,
};

struct DiffFile {
    u32 path;                   // offset into text: new path (repo-relative, '/' separators)
    u32 old_path;               // offset into text: old path for renames / copies, else same as path
    u8 status;                  // DiffFileStatus
    bool binary;                // "Binary files differ": no lines
    bool too_large;             // over the caller's limit: not parsed, no lines (the view offers "show anyway")
    bool submodule;             // a gitlink change ("Subproject commit ...")
    u32 old_mode, new_mode;     // octal file modes (0100644 ...), 0 if unknown
    u32 added, removed;         // line counts over all hunks
    Vec<DiffHunk> hunks;
    Vec<DiffLine> lines;
    Vec<char> text;             // NUL-separated strings; offset 0 is ""
};

inline const char* diff_str(const DiffFile* f, u32 off) { return off < f->text.count ? f->text.data + off : ""; }
void diff_file_free(DiffFile* f);
