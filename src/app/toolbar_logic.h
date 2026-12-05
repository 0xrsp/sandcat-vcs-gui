#pragma once
// Toolbar / repository / branch / sync logic without ImGui (workstream H): the pure decisions (sync button state,
// branch and folder name rules, the repository list grouping, clone input) and the task bodies that run git. The
// views (toolbar.cpp, dialogs_repo.cpp, dialogs_branch.cpp, dialog_*.cpp) run the bodies on worker threads; the
// tests (tests/test_toolbar_logic.cpp) call them directly on temp repositories with local bare remotes.
//
// Requests carry copies of every string (paths, refs, credential helper): a worker never points into a snapshot.
#include "zc/vec.h"
#include "git/branch.h"
#include "git/merge.h"
#include "git/remote.h"
#include <atomic>

// ---- sync button ------------------------------------------------------------------------------------------------

enum TbSyncKind : u8 {
    TBS_NONE,               // no snapshot yet
    TBS_PUBLISH_REPO,       // no remote at all: the publish dialog
    TBS_PUBLISH_BRANCH,     // no upstream (or it is gone): push --set-upstream
    TBS_PULL,               // behind (maybe also ahead: diverged)
    TBS_PUSH,               // ahead only
    TBS_FETCH,              // up to date, detached, or no commit yet
};

struct TbSyncInput {
    u32 remote_count;
    bool has_upstream;      // the branch tracks a remote branch
    bool upstream_gone;     // ... that no longer exists
    bool detached;
    bool initial;           // no commit on the branch yet
    bool has_ab;
    u32 ahead, behind;
};

struct TbSync {
    u8 kind;                // TbSyncKind
    bool diverged;          // ahead and behind: pull asks merge / rebase, the dropdown offers force push
};
TbSync tb_sync_state(const TbSyncInput* in);

// ---- names ------------------------------------------------------------------------------------------------------

// A branch name git accepts (`git check-ref-format --branch` rules + no leading '-').
bool tb_branch_name_valid(const char* name);
// GitHub Desktop's cleanup while typing: runs of characters git refuses (space, ~ ^ : ? * [ \ control) and ".."
// become '-', leading '-' / '.' / '/' and trailing '.' / '/' / ".lock" go, "//" becomes "/", "@{" -> "@-".
const char* tb_branch_name_sanitize(const char* in, char* out, u32 cap);
// A folder name Windows accepts: not empty, no <>:"/\|?* or control characters, not "." / "..", no trailing
// '.' / ' ', not a reserved device name (CON, NUL, COM1, ...).
bool tb_folder_name_valid(const char* name);

// Clone dialog input: "owner/name" -> https://<host>/owner/name.git (host null / "" = github.com); anything else
// (https / ssh URL, local path, file:// URL) is used as given. *name = the last path segment without ".git" (the
// default folder name). False when nothing usable is left.
bool tb_clone_input(const char* input, const char* host, char* url, u32 url_cap, char* name, u32 name_cap);

// '/' -> '\', no trailing separator (except "C:\"). In place; returns p.
char* tb_path_native(char* p);
// dir + '\' + name into out (false when it doesn't fit).
bool tb_path_join(const char* dir, const char* name, char* out, u32 cap);
// The last path segment ("C:\a\b\" -> "b").
const char* tb_path_leaf(const char* path, char* out, u32 cap);

// ---- repository list ------------------------------------------------------------------------------------------

struct TbRepoKey {
    const char* owner;      // GitHub owner from origin's URL; "" or null = not on GitHub ("Other")
    const char* name;       // display name (alias / folder name)
};
// Rows sorted by owner (case-insensitive; "Other" last), then name. order[i] = key index of row i, section[i] its
// section; names[s] = the title of section s (an owner string of `keys`, or "Other"). Returns the section count
// (at most section_cap; later owners share the last section).
u32 tb_repo_order(const TbRepoKey* keys, u32 n, u32* order, u8* section, const char** names, u32 section_cap);
// Linked worktrees (linked[i]; common[i] = the shared git dir) move right after the listed repository with the same
// common dir that isn't linked (their main worktree), as its children (depth 1), keeping their order; those whose main
// worktree isn't listed stay where they are (depth 0). in: n key indices (tb_repo_order's order); out / depth: n each.
void tb_repo_group_worktrees(const char* const* common, const bool* linked, const u32* in, u32 n, u32* out, u8* depth);
// The shared git dir of the working tree at `path`, from its .git entry without running git: a folder ->
// <path>\.git; a file "gitdir: <dir>" -> <dir>\<its commondir file> (a linked worktree: *linked = true), or <dir>
// itself without one (a submodule / separate git dir). Full native path. False when there is no usable .git entry.
bool tb_repo_common_dir(const char* path, char* out, u32 cap, bool* linked);

// ---- credentials ----------------------------------------------------------------------------------------------------

// Copied strings of repo_cred_for_url for a worker; empty = the user's own git setup.
struct TbNet {
    char cred_host[256];
    char cred_helper[1200];
};
// Fills auth from net and points opts at it (progress / cancel as given).
void tb_net_opts(const TbNet* net, GitRemoteAuth* auth, GitNetOpts* opts, ProgressFn fn, void* user, std::atomic<bool>* cancel);

// ---- sync operations --------------------------------------------------------------------------------------------

enum TbSyncOp : u8 { TBO_FETCH, TBO_PULL, TBO_PUSH, TBO_PUBLISH_BRANCH, TBO_FORCE_PUSH };

struct TbSyncReq {
    char repo[1024];
    u8 op;                      // TbSyncOp
    u8 pull_mode;               // GitPullMode (TBO_PULL)
    bool fetch_upstream_too;    // TBO_FETCH: also fetch the "upstream" remote (forks)
    char remote[256];           // the branch's remote (publish: where to; fetch: which)
    char branch[256];           // local branch (push / publish)
    char remote_branch[256];    // destination branch on the remote ("" = same name)
    char lease_sha[72];         // TBO_FORCE_PUSH: the remote branch sha we expect ("" = git's tracking ref)
    TbNet net;
};
// fetch: --prune; pull: git_pull with the mode; push / publish (--set-upstream) / force push (--force-with-lease).
bool tb_sync_run(const TbSyncReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GitOpResult* out, Err* err);

// ---- add / create / clone -------------------------------------------------------------------------------------------

struct TbAddCheck {
    u8 kind;                    // GitPathKind
    char toplevel[1024];        // repo kinds: the working tree root (native separators)
};
// git_repo_check of a folder; false (message) when git failed for another reason.
bool tb_add_check(const char* path, TbAddCheck* out, Err* err);

u32 tb_gitignore_count();                   // templates of the create dialog; 0 = "None"
const char* tb_gitignore_name(u32 i);
const char* tb_gitignore_text(u32 i);

struct TbCreateReq {
    char parent[1024];          // folder to create the repository in
    char name[256];             // its folder name
    char description[512];      // README text under the title
    bool readme;
    u32 gitignore;              // template index (0 = none)
};
// Creates parent\name (an existing folder is fine; existing README.md / .gitignore are kept), `git init -b main`,
// writes README.md / .gitignore and commits them as "Initial commit" when either was asked for. *created = the
// repository exists afterwards (a failing initial commit still leaves it). dir = the repository path.
bool tb_create_repo(const TbCreateReq* r, char* dir, u32 dir_cap, bool* created, Err* err);

struct TbCloneReq {
    char url[2048];
    char dir[1024];             // destination (must not exist or be empty)
    TbNet net;
};
bool tb_clone(const TbCloneReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GitOpResult* out, Err* err);

// Forks: a remote "upstream" -> url (kept when it already points there; another URL there is an error) and fetched
// when `fetch`.
bool tb_fork_add_upstream(const char* repo, const char* url, bool fetch, const GitNetOpts* net, Err* err);

enum TbForkBehavior : u8 { TBF_UNSET, TBF_PARENT, TBF_SELF };
// Repository config `lwgh.forkBehavior` = "parent" / "self".
bool tb_fork_behavior_get(const char* repo, u8* out, Err* err);
bool tb_fork_behavior_set(const char* repo, u8 behavior, Err* err);
u8 tb_fork_behavior_parse(const char* s);

// origin's url for every listed repository (for the picker's grouping); "" where unset / unreadable.
void tb_read_origin_urls(const char (*paths)[1024], u32 count, char (*urls)[512], std::atomic<bool>* cancel);

// ---- publish --------------------------------------------------------------------------------------------------------

// Before the GitHub repository is created: refuses when "origin" exists and !replace_origin.
bool tb_publish_precheck(const char* repo, bool replace_origin, Err* err);
// After it exists: origin -> url (added, or re-pointed when replace_origin), then `push --set-upstream origin <branch>`
// (skipped when branch is "" = no commit yet).
bool tb_publish_remote(const char* repo, const char* url, bool replace_origin, const char* branch, const GitNetOpts* net,
                       GitOpResult* out, Err* err);

// ---- branch operations ------------------------------------------------------------------------------------------------

enum TbBranchOp : u8 { TBB_NEW, TBB_RENAME, TBB_DELETE, TBB_SWITCH, TBB_MERGE, TBB_SQUASH, TBB_REBASE, TBB_UPDATE_DEFAULT };

struct TbBranchReq {
    char repo[1024];
    u8 op;                      // TbBranchOp
    char name[256];             // new: the name; rename: new name; delete / switch target; merge / squash / rebase: the other branch
    char old_name[256];         // rename: current name
    char start[256];            // new: base ("" = HEAD)
    u8 dirty;                   // GitDirtyMode: new (when switching to it) / switch
    u8 switch_kind;             // GitSwitchKind (switch)
    bool force;                 // delete: -D
    bool delete_remote;         // delete: also <remote>/<remote_branch>
    char remote[256];           // delete remote / update from default (fetched first when fetch_first)
    char remote_branch[256];    // delete: remote branch name; update from default: the default branch
    char switch_first[256];     // delete of the current branch: switch here first
    bool fetch_first;           // update from default
    char git_dir[1024];         // squash: where SQUASH_MSG is
    TbNet net;
};
// outcome GO_CONFLICTS (true) leaves the repository in the merge / rebase state for the conflicts view.
bool tb_branch_run(const TbBranchReq* r, std::atomic<bool>* cancel, GitOpResult* out, Err* err);

// ---- repository settings ----------------------------------------------------------------------------------------

struct TbRepoSettings {
    bool has_origin, has_upstream;
    char origin_url[2048];
    char upstream_url[2048];
    u8 fork_behavior;           // TbForkBehavior
    char name[256];             // local user.name / user.email ("" = not set in this repository)
    char email[256];
    Vec<char> gitignore;        // .gitignore at the root (NUL-terminated; empty when missing)
    bool gitignore_link;        // .gitignore is a link (or a folder): not read, never written (edit it in an editor)
};
// out: zeroed or loaded before (its old contents are freed).
bool tb_settings_load(const char* repo, TbRepoSettings* out, Err* err);
// Applies what differs between was and want: origin / upstream URL (add / set-url / remove upstream when emptied),
// fork behaviour, local identity (empty = unset), .gitignore (written when changed).
bool tb_settings_apply(const char* repo, const TbRepoSettings* was, const TbRepoSettings* want, Err* err);
void tb_settings_free(TbRepoSettings* s);
