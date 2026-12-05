#pragma once
// Working tree status: `git status --porcelain=v2 --branch -z --untracked-files=all [--ignore-submodules=dirty]`
// parsed into a flat table (branch header + one entry per changed / unmerged / untracked path), the conflict kind of
// unmerged entries, and the conflict marker count of a working file (read directly, bounded).
#include "git/repo.h"
#include <atomic>

// What happened to a path on one side (index vs HEAD = X, worktree vs index = Y). From porcelain's XY letters.
enum GitFileState : u8 {
    GFS_UNMODIFIED,     // '.'
    GFS_MODIFIED,       // 'M'
    GFS_TYPECHANGE,     // 'T'
    GFS_ADDED,          // 'A'
    GFS_DELETED,        // 'D'
    GFS_RENAMED,        // 'R'
    GFS_COPIED,         // 'C'
    GFS_UNMERGED,       // 'U'
    GFS_UNTRACKED,      // '?' entries (both sides)
    GFS_IGNORED,        // '!' entries
    GFS_UNKNOWN,        // any other letter
};

enum GitStatusKind : u8 {
    GSK_ORDINARY,       // '1'
    GSK_RENAME,         // '2' with R (orig_path set)
    GSK_COPY,           // '2' with C (orig_path set)
    GSK_UNMERGED,       // 'u'
    GSK_UNTRACKED,      // '?'
    GSK_IGNORED,        // '!'
};

// Conflict kind of an unmerged entry, from its XY pair.
enum GitConflictKind : u8 {
    GCK_NONE,
    GCK_BOTH_DELETED,       // DD
    GCK_ADDED_BY_US,        // AU
    GCK_DELETED_BY_THEM,    // UD
    GCK_ADDED_BY_THEM,      // UA
    GCK_DELETED_BY_US,      // DU
    GCK_BOTH_ADDED,         // AA
    GCK_BOTH_MODIFIED,      // UU
};

struct GitStatusEntry {
    u8 kind;                // GitStatusKind
    char x, y;              // raw XY letters ('.' = unchanged; '?' / '!' for untracked / ignored)
    u8 index_state;         // GitFileState of X
    u8 worktree_state;      // GitFileState of Y
    u8 conflict;            // GitConflictKind (unmerged only)
    u8 score;               // rename / copy similarity 0..100
    bool submodule;         // "S..." field
    bool sub_commit_changed, sub_modified, sub_untracked;   // submodule flags C / M / U
    u32 mode_head, mode_index, mode_worktree;               // octal modes as numbers (0100644 -> 0x81A4); 0 if absent
    u32 mode_stage[3];      // unmerged: stage 1 (base), 2 (ours), 3 (theirs) modes
    u32 oid_head, oid_index;    // text offsets (ordinary / rename / copy)
    u32 oid_stage[3];       // text offsets (unmerged)
    u32 path;               // text offset: repo-relative path, '/' separators
    u32 orig_path;          // text offset: rename / copy source ("" otherwise)
};

struct GitStatus {
    u32 branch_oid;         // text offset; "" when (initial)
    u32 branch_head;        // text offset: branch name; "" when detached
    u32 upstream;           // text offset: "origin/main"; "" when none
    bool initial;           // unborn branch
    bool detached;
    bool has_ab;            // ahead / behind known (upstream exists and is not gone)
    u32 ahead, behind;
    u32 conflicted;         // number of unmerged entries
    Vec<GitStatusEntry> entries;
    Vec<char> text;
};
inline const char* git_status_str(const GitStatus* s, u32 off) { return git_text_get(&s->text, off); }

struct GitStatusOpts {
    bool ignore_submodule_dirty = true;     // --ignore-submodules=dirty (submodule commit changes still show)
    bool no_untracked = false;              // --untracked-files=no instead of =all
    // --ignored=matching: also '!' entries for paths matching an ignore pattern; a directory matching one is one
    // "dir/" entry (git doesn't descend; directories holding tracked files are never listed whole). Costs ~nothing:
    // git checks those paths anyway. The repository session uses them to drop watcher events (app/repo_logic.h).
    bool ignored_matching = false;
    std::atomic<bool>* cancel = nullptr;
};

// Runs git status in repo (opts may be null for the defaults).
bool git_status(const char* repo, const GitStatusOpts* opts, GitStatus* out, Err* err);
// Parses porcelain v2 -z output. Malformed records are skipped: returns false with a message then, but `out` keeps
// every well-formed entry (always free it).
bool git_status_parse(const char* data, u32 len, GitStatus* out, Err* err);
void git_status_free(GitStatus* s);

u8 git_file_state(char c);                          // GitFileState of one XY letter
u8 git_conflict_kind(char x, char y);               // GitConflictKind of an XY pair (GCK_NONE if not a conflict)
const char* git_conflict_kind_name(u8 kind);        // "both modified", "deleted by them", ...

// Number of conflict regions: lines starting with "<<<<<<< " (or exactly "<<<<<<<"). Binary-safe.
u32 git_count_conflict_markers(const char* data, u64 len);
// Same over the working file repo/path, reading at most max_bytes (0 = 64 MiB). Rejects unsafe paths and links on the
// way (git_worktree_open, git/index.h); a link or a folder is never followed: 0 markers.
bool git_conflict_markers(const char* repo, const char* path, u64 max_bytes, u32* count, Err* err);
