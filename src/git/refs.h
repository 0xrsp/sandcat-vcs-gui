#pragma once
// Branches and tags: local + remote branches with upstream tracking (`git for-each-ref refs/heads refs/remotes`), tags
// (`git for-each-ref refs/tags`), the default branch (refs/remotes/<remote>/HEAD, else main / master), ahead / behind
// between two refs (`git rev-list --left-right --count a...b`), recent branches from the HEAD reflog
// (`git log -g --format=%gs`, "checkout: moving from X to Y").
#include "git/repo.h"

struct GitBranch {
    u32 refname;            // text offset: "refs/heads/main", "refs/remotes/origin/main"
    u32 name;               // "main", "origin/main"
    u32 remote;             // remote branches: "origin" (text before the first '/'); local: upstream's remote
    u32 sha;
    u32 upstream;           // local only: "refs/remotes/origin/main" ("" when none)
    u32 upstream_name;      // "origin/main"
    u32 worktree;           // local: absolute path of the worktree that has it checked out (incl. this one), else ""
    u32 subject;            // tip commit subject
    i64 committer_time;     // tip commit date (unix seconds)
    i32 committer_tz;       // minutes east of UTC
    u32 ahead, behind;      // vs upstream (local only)
    bool remote_branch;
    bool is_head;           // HEAD points at it
    bool upstream_gone;     // upstream configured but the remote branch is gone
};

struct GitRemoteHead {
    u32 remote;             // "origin"
    u32 branch;             // "main" (target of refs/remotes/origin/HEAD)
};

struct GitRefs {
    Vec<GitBranch> branches;            // locals then remotes, by refname; refs/remotes/*/HEAD symrefs excluded
    Vec<GitRemoteHead> remote_heads;
    u32 head;                           // index of the HEAD branch in branches, or ~0u (detached / unborn)
    Vec<char> text;
};
inline const char* git_refs_str(const GitRefs* r, u32 off) { return git_text_get(&r->text, off); }

bool git_branches(const char* repo, GitRefs* out, Err* err);     // = git_branches_ex(GIT_TRACK_ALL)
enum GitTrackMode : u8 {
    GIT_TRACK_ALL,          // ahead / behind / gone of every local branch (`%(upstream:track)`: a history walk each)
    GIT_TRACK_GONE_ONLY,    // ahead / behind left 0; upstream_gone = the upstream ref isn't in the list (same answer)
};
bool git_branches_ex(const char* repo, u8 track, GitRefs* out, Err* err);
// upstream_gone of every local branch whose upstream (refs/heads/ or refs/remotes/) isn't listed in r.
void git_refs_mark_gone(GitRefs* r);
// Parses the for-each-ref output of git_branches (records "f1 0x1E f2 ... NUL LF").
bool git_branches_parse(const char* data, u32 len, GitRefs* out, Err* err);
void git_refs_free(GitRefs* r);
// Index of a branch by short name ("main" / "origin/main"), or ~0u.
u32 git_refs_find(const GitRefs* r, const char* name, bool remote);
// Default branch name ("main") from a branch list: the HEAD of `remote` (null: "origin", else the first remote
// with a HEAD), else a local or remote main / master. "" when none.
const char* git_refs_default_branch(const GitRefs* r, const char* remote);
// Same, listing branches first. Writes the name (or "") into out.
bool git_default_branch(const char* repo, const char* remote, char* out, u32 cap, Err* err);

struct GitTag {
    u32 refname;            // "refs/tags/v1.0"
    u32 name;               // "v1.0"
    u32 sha;                // commit (or other object) the tag points at, peeled one level
    u32 tag_object;         // annotated: the tag object's sha; "" for lightweight
    u32 subject;            // annotated: tag message subject; lightweight: commit subject
    i64 time;               // creator date: tagger (annotated) or committer (lightweight)
    bool annotated;
};

struct GitTags {
    Vec<GitTag> tags;       // newest first
    Vec<char> text;
};
inline const char* git_tags_str(const GitTags* t, u32 off) { return git_text_get(&t->text, off); }
bool git_tags(const char* repo, GitTags* out, Err* err);
bool git_tags_parse(const char* data, u32 len, GitTags* out, Err* err);
void git_tags_free(GitTags* t);

// The full refname of a short branch name: "main" -> "refs/heads/main", "origin/main" -> "refs/remotes/origin/main"
// (a local branch wins). git itself resolves a short name as a tag first, so a tag "main" / "origin/main" fetched from
// a remote would otherwise replace the branch the user picked. Only qualified when such a ref (refs/<n>,
// refs/tags/<n>) exists, so merge messages keep the short name; names starting with "refs/", full shas and names
// that are no branch come back unchanged. One git run (skipped for those). Returns out ("" when it doesn't fit).
const char* git_branch_ref(const char* repo, const char* name, char* out, u32 cap);

// Commits reachable from a but not b (*ahead) and from b but not a (*behind). Branch names are qualified
// (git_branch_ref).
bool git_ahead_behind(const char* repo, const char* a, const char* b, u32* ahead, u32* behind, Err* err);

// Local branches most recently checked out (newest first, unique, only existing ones, at most limit). Includes the
// current branch when it was checked out by a recorded checkout.
bool git_recent_branches(const char* repo, u32 limit, GitStrList* out, Err* err);
// Same with the local branch names taken from `refs` (one process less).
bool git_recent_branches_of(const char* repo, const GitRefs* refs, u32 limit, GitStrList* out, Err* err);
// The reflog part: from `%gs` messages (NUL-separated, newest first) and the existing local branch names.
void git_recent_from_reflog(const char* data, u32 len, const GitStrList* existing, u32 limit, GitStrList* out);
