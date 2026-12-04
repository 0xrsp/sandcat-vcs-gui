#pragma once
// Creating and undoing commits (docs/DESIGN.md §6.4 step 4):
//   commit          `git commit -F - --cleanup=strip [--amend]` (message on stdin), then `git rev-parse HEAD`
//   undo            `git reset -q --soft <first parent>`; root commit: `git update-ref -d <branch> <sha>` (index kept,
//                   the branch becomes unborn); the message comes from `git log -1 --format=%B`
//   identity check  `git config --get-regexp` for user / author / committer name + email (+ GIT_AUTHOR_* env)
// The index content is prepared beforehand (git/index.h git_index_prepare_commit).
#include "core/err.h"
#include "core/vec.h"

struct GitCommitOpts {
    const char* message;                // summary, blank line, description (trailers below are appended)
    const char* const* coauthors;       // "Name <email>" -> "Co-authored-by: Name <email>" trailers
    u32 coauthor_count;
    bool amend;                         // replace HEAD (message = the new full message)
    bool allow_empty;                   // --allow-empty (nothing staged)
};

struct GitCommitResult {
    char sha[72];                       // the new HEAD
};

// Checks the identity, then commits the index. On a missing identity the error is recognizable with
// git_identity_missing(err).
bool git_commit_create(const char* repo, const GitCommitOpts* o, GitCommitResult* out, Err* err);
// The full message: message with trailing blank lines trimmed, then the co-author trailers (after a blank line, or
// joined to an existing trailer block; duplicates skipped). NUL-terminated.
void git_commit_message_build(const char* message, const char* const* coauthors, u32 count, Vec<char>* out);

struct GitCommitUndo {
    char sha[72];                       // the undone commit
    Vec<char> message;                  // its full message (NUL-terminated) for the commit box
    bool was_root;                      // the branch is unborn now
};
// Undoes HEAD keeping index and working tree (the commit's changes become staged). Fails on a detached HEAD at a
// root commit and when there is no commit.
bool git_commit_undo(const char* repo, GitCommitUndo* out, Err* err);
void git_commit_undo_free(GitCommitUndo* u);

struct GitIdentity {
    char name[256];
    char email[256];
};
// The identity commits get: from config (user.* / author.*) or the GIT_AUTHOR_* environment. False with the
// identity error when name or email is missing.
bool git_identity_check(const char* repo, GitIdentity* out, Err* err);
// The error from a missing identity (our check or git's "Please tell me who you are").
bool git_identity_missing(const Err* err);
