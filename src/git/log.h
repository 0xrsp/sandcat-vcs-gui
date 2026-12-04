#pragma once
// History: paged commit lists (`git log -z --decorate=full --date=raw --format=<fields 0x1E-separated>`), message /
// author / sha search, the unpushed set (`git rev-list @{u}..HEAD`, without upstream `HEAD --not --remotes`), and
// commit details: full message + changed files (`git diff-tree -r -z -M --raw --numstat`, merges vs first parent).
#include "git/repo.h"
#include <atomic>

enum GitRefKind : u8 {
    GIT_REF_HEAD,       // "HEAD" (detached HEAD, or the HEAD of "HEAD -> branch")
    GIT_REF_LOCAL,      // refs/heads/...
    GIT_REF_REMOTE,     // refs/remotes/... (incl. "origin/HEAD")
    GIT_REF_TAG,        // refs/tags/...
    GIT_REF_OTHER,      // refs/stash, notes, "grafted" (shallow boundary)
};

struct GitCommitRef {
    u8 kind;            // GitRefKind
    bool head;          // the branch HEAD points at ("HEAD -> main")
    u32 name;           // text offset: short name ("main", "origin/main", "v1.0", "HEAD")
    u32 full;           // text offset: full refname ("refs/heads/main"); "HEAD" / "grafted" as-is
};

struct GitCommit {
    u32 sha;                            // text offset
    u32 parent_first, parent_count;     // range in GitLog.parents
    u32 ref_first, ref_count;           // range in GitLog.refs
    u32 author_name, author_email;
    i64 author_time;                    // unix seconds
    i32 author_tz;                      // minutes east of UTC (+0100 -> 60)
    u32 committer_name, committer_email;
    i64 committer_time;
    i32 committer_tz;
    u32 subject;                        // first paragraph, joined into one line (%s)
    u32 body;                           // rest of the message (%b)
    u32 message;                        // raw full message (%B); only with GitLogOpts.full_message
};

struct GitLog {
    Vec<GitCommit> commits;
    Vec<u32> parents;                   // text offsets of parent shas
    Vec<GitCommitRef> refs;
    Vec<char> text;
    bool truncated;                     // git_log stopped at GitLogOpts.max_bytes: fewer commits than asked, more follow
};
constexpr u64 GIT_LOG_MAX_BYTES = 128ull << 20;    // default output cap of one git_log / git_log_search run
inline const char* git_log_str(const GitLog* l, u32 off) { return git_text_get(&l->text, off); }
inline const char* git_commit_parent(const GitLog* l, const GitCommit* c, u32 i) {
    return i < c->parent_count && c->parent_first + i < l->parents.count ? git_log_str(l, l->parents.data[c->parent_first + i]) : "";
}
void git_log_free(GitLog* l);

struct GitLogOpts {
    const char* rev = nullptr;          // commit, ref or range ("main", "a..b", "a...b"); null = HEAD
    bool all = false;                   // --all instead of rev
    const char* path = nullptr;         // only commits touching this path (repo-relative)
    u32 skip = 0;                       // --skip
    u32 max_count = 0;                  // -n (0 = no limit)
    const char* grep = nullptr;         // --grep (message)
    const char* author = nullptr;       // --author (name / email); git ANDs it with grep
    bool ignore_case = false;           // -i
    bool fixed_strings = false;         // -F
    bool first_parent = false;
    bool full_message = false;          // fill GitCommit.message (%B; body derived from it)
    std::atomic<bool>* cancel = nullptr;
    // Revisions on stdin (`--stdin`: one per line, "^sha" excludes) instead of rev / all; must not be empty (git
    // would fall back to HEAD).
    const char* stdin_revs = nullptr;
    u32 stdin_len = 0;
    // Output cap (0 = GIT_LOG_MAX_BYTES): git is stopped there; the complete commits are kept and `truncated` set. Not
    // even one complete commit (a hostile multi-MB message): false, "too large".
    u64 max_bytes = 0;
};

// Runs git log. An unborn HEAD (no commits yet) gives an empty list, not an error.
bool git_log(const char* repo, const GitLogOpts* o, GitLog* out, Err* err);
// Parses the -z output of git_log's format (full_message: last field is %B instead of %b). Records with too few
// fields are skipped: false + message then, `out` keeps the good ones.
bool git_log_parse(const char* data, u32 len, bool full_message, GitLog* out, Err* err);
// Parses one %D (with --decorate=full) list into out->refs; returns the number added.
u32 git_log_parse_refs(const char* d, u32 len, GitLog* out);

// History filter: commits whose message or author contains `query` (case-insensitive, fixed string), plus the commit
// a hex `query` (4+ chars) abbreviates. Newest first (committer date), unique, at most max_count (0 = 1000).
bool git_log_search(const char* repo, const char* rev, const char* query, u32 max_count, GitLog* out, Err* err);

// Commits on HEAD not pushed: `@{u}..HEAD`, or with no (or a gone) upstream every commit not on any remote branch.
// Unborn HEAD: empty. max_count 0 = no limit. *has_upstream (optional) tells which query ran.
bool git_unpushed(const char* repo, u32 max_count, GitStrList* out, bool* has_upstream, Err* err);

// ---- commit detail ----

struct GitCommitFile {
    char status;            // 'A' 'M' 'D' 'R' 'C' 'T' 'U' 'X' (diff-tree --raw letter)
    u8 score;               // rename / copy similarity
    bool binary;            // numstat "-\t-"
    u32 path;               // text offset (in GitCommitDetail.log.text)
    u32 old_path;           // text offset: rename / copy source, else same as path
    u32 old_mode, new_mode; // octal modes as numbers
    u32 added, removed;     // lines (0 for binary)
};

struct GitCommitDetail {
    GitLog log;             // exactly one commit, with message; file strings live in log.text too
    Vec<GitCommitFile> files;
};
inline const char* git_detail_str(const GitCommitDetail* d, u32 off) { return git_text_get(&d->log.text, off); }

// Message + changed files of one commit (merges: against the first parent; root: against the empty tree).
bool git_commit_detail(const char* repo, const char* rev, GitCommitDetail* out, Err* err);
// Parses `diff-tree -r -z --raw --numstat` output into files (strings appended to text).
bool git_diff_tree_parse(const char* data, u32 len, Vec<GitCommitFile>* files, Vec<char>* text, Err* err);
void git_commit_detail_free(GitCommitDetail* d);
