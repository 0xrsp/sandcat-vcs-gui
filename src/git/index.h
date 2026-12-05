#pragma once
// The index and working-tree writes of the Changes view (docs/DESIGN.md §6.4):
//   stage / unstage whole files     `git add -A` / `git reset -q` (unborn HEAD: `git rm --cached`), paths on stdin
//                                   (`--pathspec-from-file=- --pathspec-file-nul`, literal pathspecs)
//   apply a patch to the index      `git apply --cached --recount --whitespace=nowarn -`
//   prepare the index for a commit  reset listed paths, `git add -A` fully selected ones, apply one patch for the
//                                   partially selected ones
//   discard                         tracked: `git restore --source=HEAD --staged --worktree`; untracked / added:
//                                   Recycle Bin (SHFileOperationW + FOF_ALLOWUNDO, never a hard delete);
//                                   selected lines: `git apply -R` of a discard patch (git/patch.h)
//   .gitignore                      append patterns
//   working-tree files              open / read / write one file without following links (git_worktree_open)
// `repo` is the working-tree root; paths are repository-relative with '/' separators.
#include "git/patch.h"

bool git_stage_paths(const char* repo, const char* const* paths, u32 count, Err* err);
bool git_unstage_paths(const char* repo, const char* const* paths, u32 count, Err* err);

// Applies a unified-diff patch to the index only (working tree untouched). An empty patch is a no-op.
bool git_index_apply_patch(const char* repo, const char* patch, u32 size, Err* err);
// Applies a patch to the working tree only (reverse = `-R`). An empty patch is a no-op.
bool git_worktree_apply_patch(const char* repo, const char* patch, u32 size, bool reverse, Err* err);

// One file of the Changes list for a commit.
struct GitIndexEntry {
    const char* path;
    const char* old_path;           // source of a rename (also reset / staged), else null
    const DiffFile* diff;           // HEAD vs working tree (git_diff_worktree / git_diff_untracked); PARTIAL only
    const DiffSelection* sel;       // PARTIAL only
    u8 state;                       // DiffSelState: NONE = leave out, ALL = whole file, PARTIAL = selected lines
};
// Makes the index contain exactly HEAD + the selected changes of these files (paths not listed are untouched):
// 1. reset every listed path (and old path), 2. `git add -A` the ALL ones, 3. one stage patch for the PARTIAL ones.
bool git_index_prepare_commit(const char* repo, const GitIndexEntry* files, u32 count, Err* err);

// Whole-file discard. status (DiffFileStatus) decides how: MODIFIED / DELETED / TYPECHANGE are restored from HEAD
// (index and working tree); ADDED / UNTRACKED files go to the Recycle Bin and leave the index; RENAMED / COPIED:
// the new path goes to the Recycle Bin, a renamed file's old path is restored from HEAD.
struct GitDiscardFile {
    const char* path;
    const char* old_path;           // renames / copies, else null
    u8 status;                      // DiffFileStatus
};
bool git_discard_files(const char* repo, const GitDiscardFile* files, u32 count, Err* err);
// Removes exactly the selected changes of a HEAD-vs-working-tree diff from the working-tree file.
bool git_discard_lines(const char* repo, const DiffFile* f, const DiffSelection* s, Err* err);
// Moves repo/<path> files to the Recycle Bin (missing files are skipped). Exposed for tests / other areas.
// Every path goes through git_worktree_path_w first.
bool git_recycle_paths(const char* repo, const char* const* paths, u32 count, Err* err);
// Same, but never deletes anything for good and never shows shell UI (safe on worker threads): IFileOperation with
// FOFX_RECYCLEONDELETE and a progress sink that refuses every item the shell would delete permanently (too big for
// the bin, a drive without one). Those stay in place and their indices into `paths` go to `not_recycled` (the caller
// asks the user in-app); the call still succeeds. `owner_hwnd` (HWND, may be null) owns any shell window that still
// appears. Every path goes through git_worktree_path_w first. (src/git/recycle.cpp)
bool git_recycle_paths_ex(const char* repo, const char* const* paths, u32 count, void* owner_hwnd, Vec<u32>* not_recycled,
                          Err* err);
// repo\rel as a UTF-16 path for deleting / writing / opening a working-tree entry, or false (err says why) when rel
// isn't a safe working-tree path (core/pathsafe.h path_rel_safe: no "..", drives, streams, device names, .git, ...),
// doesn't fit, or a folder between the repository root and the entry is a junction / symlink / file. The entry
// itself may be a link. A trailing '/' (folder entry) is dropped. "Link" = a name-surrogate reparse point (symlink,
// junction, WSL symlink, ...); OneDrive placeholders and compressed / deduplicated entries are ordinary.
bool git_worktree_path_w(const char* repo, const char* rel, wchar_t* out, u32 cap, Err* err);

// Reading / writing one working-tree file without ever following a link. A repository can check out a symlink
// (core.symlinks + Developer Mode): opening its target could make Windows connect to \\host\share (NTLM hash leak)
// just by reading, and writing through it would change a file outside the repository.
enum GitWorktreeOpen : u8 {
    GWO_OK,
    GWO_MISSING,        // no such file (read only; writing creates it)
    GWO_NOT_FILE,       // a link (the entry itself) or a folder: not opened
    GWO_ERROR,          // unsafe path / link on the way (git_worktree_path_w), sharing violation, ...
};
// Opens repo/rel: path checked by git_worktree_path_w, the entry opened with FILE_FLAG_OPEN_REPARSE_POINT and refused
// when it is a link or a folder. write: read + write access, created when missing (OPEN_ALWAYS), file pointer at 0;
// else read-only, existing only. *handle (a HANDLE, close with CloseHandle) is set only on GWO_OK; err on the rest.
u8 git_worktree_open(const char* repo, const char* rel, bool write, void** handle, Err* err);
// Reads at most max_bytes of repo/rel through git_worktree_open into out (NUL-terminated, count excludes the NUL;
// *truncated, optional, tells whether the file was longer). Returns a GitWorktreeOpen (GWO_ERROR for a read error).
u8 git_worktree_read(const char* repo, const char* rel, u32 max_bytes, Vec<char>* out, bool* truncated, Err* err);
// Replaces the content of repo/rel (created when missing) through git_worktree_open: never written through a link.
bool git_worktree_write(const char* repo, const char* rel, const char* data, u32 len, Err* err);

// Appends patterns (one per line) to repo/.gitignore: creates it when missing, adds a missing final newline first,
// keeps the file's CRLF / LF style, skips patterns already present as a line. Refused when .gitignore is a link or a
// folder (git_worktree_open).
bool git_ignore_append(const char* repo, const char* const* patterns, u32 count, Err* err);
// The .gitignore pattern matching exactly one path: "/dir/a\*b.txt" (anchored, glob characters escaped, a leading
// '#' / '!' and trailing spaces escaped). False if it doesn't fit.
bool git_ignore_pattern_for_path(const char* path, char* out, u32 cap);
