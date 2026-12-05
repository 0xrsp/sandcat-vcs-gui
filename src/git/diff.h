#pragma once
// One file's diff, parsed from `git diff` unified output into flat tables (docs/DESIGN.md §6.4). The GUI's diff view
// renders it; partial staging / discarding builds patches from a line selection over it (git/patch.h).
// Runners: `git diff --no-ext-diff --no-textconv --patch [-w] [-U<n>] [-M] <revs> -- <paths>` (working tree vs HEAD,
// untracked via `--no-index -- NUL <path>`, commit vs first parent, any two revs) and `git cat-file blob` for raw bytes.
#include "core/err.h"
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

// ---- additions (workstream B) ----

struct DiffOpts {
    bool ignore_whitespace;     // -w
    bool no_renames;            // --no-renames (default: -M rename detection)
    i32 context;                // -U<n>; negative = git's default (3)
    u64 max_bytes;              // a file's diff text over this -> too_large (0 = no limit). The one-file runners stop
                                // git once its output passes it (status then MODIFIED / RENAMED, no hunks)
    u32 max_lines;              // more diff lines than this -> too_large (0 = no limit)
    u64 max_total_bytes;        // git_diff_revs_all: stop git once the whole output passes this (0 =
                                // DIFF_SET_MAX_BYTES); the files read completely are kept, DiffSet.truncated set
};
constexpr u64 DIFF_SET_MAX_BYTES = 256ull << 20;

// Several files' diffs (a commit, a stash, two revs).
struct DiffSet {
    Vec<DiffFile> files;
    bool truncated;             // stopped at DiffOpts.max_total_bytes: more files follow
};
void diff_set_free(DiffSet* s);

// Parses the first file of unified `git diff` output in data[0..size) (bytes; need not be NUL-terminated).
// Empty input gives an empty DiffFile (no hunks, path ""). On malformed / truncated input returns false with a
// message; `out` still holds what was parsed and must be freed either way. opts may be null (no limits).
bool diff_parse(const char* data, u64 size, const DiffOpts* opts, DiffFile* out, Err* err);
// Parses every file ("diff --git" section) of the output; bytes before the first section are skipped. A section
// that fails to parse is kept (partially) and the call returns false with the first message.
bool diff_parse_all(const char* data, u64 size, const DiffOpts* opts, DiffSet* out, Err* err);

// Working-tree file vs HEAD (`git diff HEAD -- [old_path] path`; unborn HEAD: vs the empty tree). old_path (may be
// null) = the source of a staged rename, diffed with -M so the result is one renamed file. No changes: an empty
// DiffFile with path set.
bool git_diff_worktree(const char* repo, const char* path, const char* old_path, const DiffOpts* opts, DiffFile* out,
                       Err* err);
// Untracked file vs nothing (`git diff --no-index -- NUL path`); status DFS_UNTRACKED.
bool git_diff_untracked(const char* repo, const char* path, const DiffOpts* opts, DiffFile* out, Err* err);
// One file of a commit vs its first parent (root commit: vs the empty tree).
bool git_diff_commit(const char* repo, const char* sha, const char* path, const char* old_path, const DiffOpts* opts,
                     DiffFile* out, Err* err);
// One file between two revisions (rev_a null = the empty tree).
bool git_diff_revs(const char* repo, const char* rev_a, const char* rev_b, const char* path, const char* old_path,
                   const DiffOpts* opts, DiffFile* out, Err* err);
// Every file between two revisions (rev_a null = the empty tree), or of a commit vs its first parent when rev_b is
// null (rev_a = the commit).
bool git_diff_revs_all(const char* repo, const char* rev_a, const char* rev_b, const DiffOpts* opts, DiffSet* out,
                       Err* err);

// Raw bytes (image diffs): the blob at rev:path (`git cat-file blob`) / the working-tree file. Over max_bytes
// (0 = DIFF_BLOB_MAX_BYTES for blobs, no limit for files) fails with a message. out needs vec_free. The working-tree
// file is never read through a link (git_worktree_open, git/index.h): a link or a link on the way fails.
constexpr u64 DIFF_BLOB_MAX_BYTES = 1ull << 30;
bool git_blob_bytes(const char* repo, const char* rev, const char* path, u64 max_bytes, Vec<u8>* out, Err* err);
bool git_worktree_bytes(const char* repo, const char* path, u64 max_bytes, Vec<u8>* out, Err* err);

// The empty tree's object id for this repository's hash (sha1 / sha256): `git rev-parse --show-object-format` +
// git_empty_tree_id (git/repo.h; callers holding a GitRepoInfo can use that directly, without a process).
bool diff_empty_tree(const char* repo, char* out, u32 cap, Err* err);
// Whether `rev` is safe to pass as a git argument (non-empty, no leading '-', no control characters).
bool diff_rev_ok(const char* rev);
// Whether `path` is a plain repository-relative path (non-empty, not absolute, no drive / stream ':', no "..").
bool diff_path_ok(const char* path);
// HEAD has no commit yet (unborn branch): git_head_commit (git/repo.h) says so.
bool diff_head_unborn(const char* repo);
