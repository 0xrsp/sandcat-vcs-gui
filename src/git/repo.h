#pragma once
// Repository discovery and state: open a repository from any path inside it (`git rev-parse`, `git symbolic-ref`),
// classify a folder for "add repository", `git init -b <branch>`, and the in-progress operation (merge / rebase /
// cherry-pick / revert / am / bisect) read straight from files in the git dir (no process).
// Also the small helpers shared by the read-side results (git/status.h, log.h, refs.h, config.h): text buffers with
// u32 offsets (offset 0 = ""), a string list, and a bounded file read (git names for the core/text.h helpers).
#include "core/text.h"
#include "git/git.h"

// ---- shared helpers ----

// Appends s[0..len) + NUL to a result's text buffer (initialising offset 0 = "" first). Returns the offset; 0 for an
// empty string or out of memory. (= text_add)
u32 git_text_add(Vec<char>* text, const char* s, u32 len);
u32 git_text_add_str(Vec<char>* text, const char* s);
inline const char* git_text_get(const Vec<char>* text, u32 off) { return text_get(text, off); }

// A list of strings (shas, branch names): items are offsets into text.
struct GitStrList {
    Vec<u32> items;
    Vec<char> text;
};
inline const char* git_str_list_get(const GitStrList* l, u32 i) { return i < l->items.count ? git_text_get(&l->text, l->items.data[i]) : ""; }
bool git_str_list_contains(const GitStrList* l, const char* s);     // linear scan
void git_str_list_free(GitStrList* l);

// Reads up to max_bytes of a file (UTF-8 path) into out (NUL-terminated, count excludes the NUL). False when it can't
// be opened. *truncated (optional) tells whether the file was longer.
bool git_read_file(const char* path, u32 max_bytes, Vec<char>* out, bool* truncated = nullptr);

// ---- open / discover ----

enum GitObjectFormat : u8 { GIT_OBJECT_SHA1, GIT_OBJECT_SHA256 };

struct GitRepoInfo {
    u32 toplevel;           // absolute working tree root ('/' separators); "" for bare repos / inside the git dir
    u32 prefix;             // the opened path relative to toplevel ("sub/dir/"), "" at the root
    u32 git_dir;            // absolute git dir of this worktree
    u32 common_dir;         // absolute shared git dir (differs from git_dir in linked worktrees)
    u32 head_ref;           // "refs/heads/main"; "" when detached
    u32 branch;             // "main"; "" when detached
    u32 head_sha;           // commit HEAD points at; "" when unborn
    bool bare;
    bool inside_git_dir;    // the path is inside the .git directory
    bool unborn;            // no commit yet on the current branch
    bool detached;
    bool shallow;
    u8 object_format;       // GitObjectFormat
    Vec<char> text;
};
inline const char* git_repo_str(const GitRepoInfo* r, u32 off) { return git_text_get(&r->text, off); }

// Opens the repository containing `path` (3 git calls). Fails with git's message when it isn't one.
bool git_repo_open(const char* path, GitRepoInfo* out, Err* err);
void git_repo_info_free(GitRepoInfo* r);

// "Add repository" check of a folder.
enum GitPathKind : u8 {
    GIT_PATH_MISSING,       // does not exist
    GIT_PATH_NOT_DIR,       // a file
    GIT_PATH_NOT_REPO,      // a folder outside any repository
    GIT_PATH_REPO_ROOT,     // the top of a working tree
    GIT_PATH_REPO_SUBDIR,   // a folder inside a working tree: info.toplevel is the repository to add
    GIT_PATH_BARE,          // a bare repository (no working tree: not addable)
    GIT_PATH_GIT_DIR,       // inside a .git directory
};
// Fills *kind; `info` is filled for the repo kinds (free it in every case, it is zeroed otherwise). False only when
// git fails for another reason than "not a git repository" (e.g. "detected dubious ownership"), with git's message.
bool git_repo_check(const char* path, u8* kind, GitRepoInfo* info, Err* err);

// `git init -q [-b <branch>] -- <dir>` (dir is created when missing; branch null / "" = git's default).
bool git_init(const char* dir, const char* branch, Err* err);

// ---- single facts (one git call each; cheaper than git_repo_open when only this is needed) ----

// The current branch ("main"; `git symbolic-ref -q --short HEAD`). False with out = "" when HEAD is detached or git
// fails.
bool git_head_branch(const char* repo, char* out, u32 cap);
// The commit HEAD points at (`git rev-parse -q --verify HEAD`). An unborn branch is success with *unborn = true and
// out = ""; false (err = git's message) when git fails otherwise.
bool git_head_commit(const char* repo, char* out, u32 cap, bool* unborn, Err* err);
// `git rev-parse --show-object-format` -> GitObjectFormat.
bool git_object_format(const char* repo, u8* out, Err* err);
// The empty tree's object id for a GitObjectFormat (no process; diff / reset target of an unborn HEAD).
const char* git_empty_tree_id(u8 object_format);

// ---- in-progress operation ----

enum GitRepoOp : u8 { GIT_OP_NONE, GIT_OP_MERGE, GIT_OP_REBASE, GIT_OP_AM, GIT_OP_CHERRY_PICK, GIT_OP_REVERT };

struct GitRepoState {
    u8 op;                  // GitRepoOp (rebase wins over the others: it uses cherry-pick internally)
    bool bisecting;         // independent of op
    bool sequencer;         // .git/sequencer exists: a multi-commit cherry-pick / revert is in progress
    u32 step, total;        // rebase / am: at patch `step` of `total` (0 when unknown)
    u32 head;               // MERGE_HEAD / CHERRY_PICK_HEAD / REVERT_HEAD / REBASE_HEAD sha ("" if none)
    u32 message;            // MERGE_MSG (merge / cherry-pick / revert conflicts), "" if none
    u32 onto;               // rebase: sha being rebased onto
    u32 head_name;          // rebase: "refs/heads/feature" ("" when the rebase started detached)
    u32 orig_head;          // rebase: sha of the branch before the rebase
    u32 bisect_start;       // bisect: branch or sha the bisect started from
    Vec<char> text;
};
inline const char* git_state_str(const GitRepoState* s, u32 off) { return git_text_get(&s->text, off); }
const char* git_repo_op_name(u8 op);    // "none", "merge", "rebase", "am", "cherry-pick", "revert"

// Reads the state files of a git dir (GitRepoInfo.git_dir; no process).
bool git_repo_state_read(const char* git_dir, GitRepoState* out, Err* err);
// Same, resolving the git dir of `repo` first (`git rev-parse --absolute-git-dir`).
bool git_repo_state(const char* repo, GitRepoState* out, Err* err);
void git_repo_state_free(GitRepoState* s);
