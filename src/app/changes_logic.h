#pragma once
// Changes view logic without ImGui (tests/test_changes_logic.cpp): the per-file include state + line selections of
// the Changes list kept by path across status refreshes, and the bodies of the Changes tasks (commit, discard, ignore,
// stash, undo, identity). Task bodies are synchronous and run on a worker; their requests own copies of everything.
//
// Line selections refer to one diff (HEAD vs working tree, never `-w`, default context). When a file's diff is
// reloaded with a different content hash, the selection is carried over line by line (removed lines by old line
// number + text, added lines by text + occurrence), and the commit re-diffs every partially selected file on the
// worker and refuses (ChgCommitResult.stale) when it no longer matches, so stale line indices never stage wrong lines.
#include "core/hashmap.h"
#include "git/commit.h"
#include "git/index.h"
#include "git/progress.h"
#include "git/stash.h"
#include "git/status.h"

// ---- selection store ------------------------------------------------------------------------------------------

struct ChgFile {
    u32 path, old_path;         // offsets into ChgSet.text (old_path: rename source, else 0)
    u8 status;                  // DiffFileStatus (badge, how a discard works)
    u8 state;                   // DiffSelState: what a commit includes
    bool conflicted;            // unmerged entry
    bool marked;                // part of the list's multi-selection (bulk actions)
    DiffFile* diff;             // the diff `sel` refers to (owned; never a -w diff), null until loaded
    DiffSelection sel;          // valid while diff is set
    u64 hash;                   // chg_diff_hash(diff)
    bool unlimited;             // load its diff without the size limits ("show anyway")
    u32 seq;                    // view: load request that produced `diff` (older results are dropped)
    u32 gen;                    // view: snapshot generation `diff` was loaded for
};

struct ChgSet {
    Vec<ChgFile> files;         // one per status entry, in status order
    Vec<char> text;
    HashMap index;              // hash64(path) -> index into files
};

inline const char* chg_str(const ChgSet* s, u32 off) { return off < s->text.count ? s->text.data + off : ""; }
inline const char* chg_path(const ChgSet* s, u32 i) { return chg_str(s, s->files.data[i].path); }
void chg_free(ChgSet* s);
// Rebuilds the table for a new status: files keep their state / selection / diff / mark by path, new files are
// included (Desktop's default), vanished ones are dropped.
void chg_sync(ChgSet* s, const GitStatus* st);
i32 chg_find(const ChgSet* s, const char* path);        // index or -1

u8 chg_status_of(const GitStatusEntry* e);              // DiffFileStatus of a status entry
u64 chg_diff_hash(const DiffFile* f);                   // content hash (lines + text + flags)
// Adopts a freshly loaded diff (ownership moves in; freed when it equals the old one). Keeps the selection when the
// content is the same, carries it over (chg_remap) when it changed. True when the selection changed.
bool chg_adopt_diff(ChgSet* s, u32 i, DiffFile* fresh);
void chg_drop_diff(ChgSet* s, u32 i);                   // frees the diff + line selection (the state stays)
// Carries `old_sel` over `old_f` to `out` over `new_f`: removed lines match by (old line number, text), added lines
// by (text, n-th occurrence); unmatched lines follow the majority of the old selection.
void chg_remap(const DiffFile* old_f, const DiffSelection* old_sel, const DiffFile* new_f, DiffSelection* out);

u8 chg_check(const ChgSet* s, u32 i);                   // CheckState (widgets.h values: 0 off, 1 on, 2 mixed)
u8 chg_header_check(const ChgSet* s);
void chg_set_included(ChgSet* s, u32 i, bool on);       // whole file
void chg_toggle(ChgSet* s, u32 i);                      // partial / none -> all, all -> none
void chg_set_all(ChgSet* s, bool on);
void chg_set_line(ChgSet* s, u32 i, u32 line, bool on); // needs the diff
void chg_toggle_hunk(ChgSet* s, u32 i, u32 hunk);
u32 chg_included_count(const ChgSet* s);                // files with something included
u32 chg_marked_count(const ChgSet* s);

// ---- commit -------------------------------------------------------------------------------------------------

struct ChgCommitFile {
    u32 path, old_path;         // offsets into ChgCommitReq.text
    u8 state;                   // DiffSelState
    bool untracked;
    u64 hash;                   // PARTIAL: the diff the bits refer to
    u32 bits_first, bits_count; // PARTIAL: range in ChgCommitReq.bits
    u32 line_count;
};

struct ChgCommitReq {
    char repo[1024];
    Vec<ChgCommitFile> files;   // every changed file (git_index_prepare_commit needs all of them)
    Vec<u64> bits;
    Vec<char> text;             // paths, message, co-authors
    u32 message;                // full message (summary, blank line, description)
    Vec<u32> coauthors;         // offsets of "Name <email>"
    bool amend;
};

struct ChgCommitResult {
    char sha[72];
    bool stale;                 // a partially selected file changed since its lines were selected: nothing committed
    char stale_path[512];
    bool identity_missing;      // user.name / user.email missing (git_identity_missing)
};

// From the store (UI thread). summary / description are trimmed and joined; coauthor_lines = "Name <email>" lines.
ChgCommitReq* chg_commit_req(const ChgSet* s, const char* repo, const char* summary, const char* description,
                             const char* coauthor_lines, bool amend);
void chg_commit_req_free(ChgCommitReq* r);
bool chg_commit_run(const ChgCommitReq* r, ChgCommitResult* out, Err* err);
// "Name <email>" lines -> count of valid ones; the first malformed line is copied to bad (may be null).
u32 chg_coauthors_check(const char* lines, char* bad, u32 cap);
// The summary + description of a full message (first line / rest after blank lines).
void chg_message_split(const char* message, char* summary, u32 scap, char* description, u32 dcap);

// ---- discard / ignore -------------------------------------------------------------------------------------------

struct ChgDiscardItem {
    u32 path, old_path;         // offsets into ChgDiscardReq.text
    u8 status;                  // DiffFileStatus
};
struct ChgDiscardReq {
    char repo[1024];
    Vec<ChgDiscardItem> files;
    Vec<char> text;
    bool permanent;             // the volume has no Recycle Bin and the user agreed to delete for good
    Vec<u32> not_recycled;      // result: files (indices into `files`) the shell would only delete for good
};
ChgDiscardReq* chg_discard_req(const char* repo);
void chg_discard_add(ChgDiscardReq* r, const char* path, const char* old_path, u8 status);
void chg_discard_req_free(ChgDiscardReq* r);
// Without `permanent`, recycle-kind files go to the Recycle Bin first (git_recycle_paths_ex); when some can't (too big
// for the bin, ...) nothing else happens: false with r->not_recycled set, so the caller can ask about deleting them
// for good and run again with `permanent`.
bool chg_discard_run(ChgDiscardReq* r, Err* err);
// Whether a discard of these files moves anything to the Recycle Bin (untracked / added / renamed / copied).
bool chg_discard_recycles(const ChgDiscardReq* r);
// The Recycle Bin is available for files under repo (fixed local drive; not network / removable).
bool chg_recycle_available(const char* repo);

// Selected lines of one file: re-diffs, refuses when the diff changed (stale), then `git apply -R`.
struct ChgDiscardLinesReq {
    char repo[1024];
    char path[1024];
    char old_path[1024];
    bool untracked;
    u64 hash;
    u32 line_count;
    Vec<u64> bits;
};
bool chg_discard_lines_run(const ChgDiscardLinesReq* r, bool* stale, Err* err);

// .gitignore patterns: one path ("/dir/name") or every file with its extension ("*.ext"). False when it has none.
bool chg_ignore_pattern(const char* path, bool by_extension, char* out, u32 cap);
// Appends the patterns of these paths to .gitignore.
bool chg_ignore_run(const char* repo, const char* const* paths, u32 count, bool by_extension, Err* err);

// ---- stash / undo / identity -----------------------------------------------------------------------------------

enum ChgStashOp : u8 { CHG_STASH_PUSH, CHG_STASH_POP, CHG_STASH_DROP };
struct ChgStashReq {
    char repo[1024];
    u8 op;                      // ChgStashOp
    char branch[512];           // push: the branch the stash is ours for
    i32 index;                  // push: our existing stash to drop first (-1 none); pop / drop: the stash
    char sha[72];               // ... its sha (guards against a changed list)
};
// push: drops the old stash (when replacing), then stashes everything incl. untracked files as ours for `branch`.
bool chg_stash_run(const ChgStashReq* r, GitOpResult* out, Err* err);
// One file of a stash (git_stash_files) vs its base: tracked <stash>^1..<stash>, untracked: nothing..<stash>^3.
bool chg_stash_file_diff(const char* repo, const GitStashFiles* sf, u32 i, const DiffOpts* opts, DiffFile* out, Err* err);

// Undo HEAD (soft reset), the message comes back for the commit box.
bool chg_undo_run(const char* repo, GitCommitUndo* out, Err* err);
// HEAD's full message ("" for an unborn branch).
bool chg_head_message(const char* repo, Vec<char>* out, Err* err);
// Sets user.name / user.email in the repository's config or globally.
bool chg_identity_set(const char* repo, bool global, const char* name, const char* email, Err* err);
