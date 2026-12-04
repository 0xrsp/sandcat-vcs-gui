#pragma once
// Stashes: `git stash list -z --format=...`, `git stash push [-u] [-m] [--pathspec-from-file=-]`, `pop`, `apply`,
// `drop`, and the files of a stash (`git diff-tree -r -z --name-status -M <stash>^1 <stash>` for tracked changes +
// `git ls-tree -r -z --name-only <stash>^3` for its untracked files). Per-file diffs come from git/diff.h's two-rev
// diff (tracked: <stash>^1 vs <stash>; untracked: the empty tree vs <stash>^3).
//
// "Our" stashes: switching branches in "leave my changes on this branch" mode (branch.h) stashes them with the
// message GIT_STASH_MARKER + <branch> ("On main: !!lw-gh<branch>"); git_stash_find_ours finds it again.
#include "git/progress.h"

#define GIT_STASH_MARKER "!!lw-gh"

struct GitStashEntry {
    u32 index;          // N of stash@{N}
    u32 sha;            // offset into GitStashList.text: full commit id
    u32 message;        // the message after "On <branch>: " / "WIP on <branch>: "
    u32 branch;         // branch the stash was made on ("(no branch)" when detached; "" if unknown)
    i64 time;           // committer time (unix seconds)
    bool ours;          // message is GIT_STASH_MARKER<branch>
    u32 our_branch;     // the branch named in our marker (offset; "" unless ours)
};

struct GitStashList {
    Vec<GitStashEntry> entries;     // newest first (stash@{0} first)
    Vec<char> text;                 // NUL-separated strings; offset 0 is ""
};

inline const char* git_stash_str(const GitStashList* l, u32 off) { return off < l->text.count ? l->text.data + off : ""; }
bool git_stash_list(const char* repo, GitStashList* out, Err* err);
void git_stash_list_free(GitStashList* l);
// Index into l->entries of the newest stash we made for `branch`, or -1.
i32 git_stash_find_ours(const GitStashList* l, const char* branch);

struct GitStashPushOpts {
    const char* message;            // null: git's "WIP on <branch>: <sha> <subject>"
    bool include_untracked;         // -u
    const char* const* paths;       // only these paths (via stdin); count 0 = everything
    u32 path_count;
};
// outcome GO_DONE, or GO_NOTHING when there were no local changes (true; nothing stashed).
bool git_stash_push(const char* repo, const GitStashPushOpts* o, GitOpResult* out, Err* err);

// `git stash pop|apply stash@{index}`. expect_sha (may be null) guards against the list having changed since the
// caller read it. outcome GO_DONE / GO_CONFLICTS (pop keeps the entry on conflicts, as git does). Local changes in
// the way -> GF_LOCAL_CHANGES.
bool git_stash_pop(const char* repo, u32 index, const char* expect_sha, GitOpResult* out, Err* err);
bool git_stash_apply(const char* repo, u32 index, const char* expect_sha, GitOpResult* out, Err* err);
bool git_stash_drop(const char* repo, u32 index, const char* expect_sha, GitOpResult* out, Err* err);

struct GitStashFile {
    char status;        // 'M' 'A' 'D' 'R' 'C' 'T' (git name-status letter); untracked files are 'A'
    bool untracked;     // from the stash's untracked-files commit (<stash>^3)
    u32 path;           // offset into text
    u32 old_path;       // renames / copies: source path; else same as path
};

struct GitStashFiles {
    char sha[72];               // the stash commit
    char untracked_sha[72];     // its untracked-files commit ("" when none)
    Vec<GitStashFile> files;
    Vec<char> text;
};

inline const char* git_stash_files_str(const GitStashFiles* f, u32 off) { return off < f->text.count ? f->text.data + off : ""; }
bool git_stash_files(const char* repo, u32 index, GitStashFiles* out, Err* err);
void git_stash_files_free(GitStashFiles* f);
