#pragma once
// Pieces shared by the History tab files (view_history.cpp, view_compare.cpp, history_*.cpp): the paged commit feed
// loaded on read tasks, the commit detail pane (header + files + diff), the commit context menu and its dialogs.
#include "app/diff_view.h"
#include "app/file_list.h"
#include "app/history_logic.h"
#include "imgui.h"

// ---- feed (history_feed.cpp) -------------------------------------------------------------------------------------
// A commit list of one revision, loaded page by page on read tasks. A reload keeps showing the old list until the
// new first page arrives, then swaps (no flashing empty list); `adopted` tells the view to fix scroll / selection.

struct HistFeed {
    HistList list;
    char repo[1024];
    char rev[200];              // tip sha or "sha..sha" (search: the tip)
    char query[256];            // search feed: the filter text ("" = paged log)
    u32 token;                  // the request in flight; older results are dropped
    bool loading;               // a request is in flight
    bool reloading;             // ... and it replaces the list
    bool loaded;                // `list` is of repo / rev / query (at least its first page)
    bool adopted;               // a reload was swapped in (consumed by the view)
    char old_first[72];         // first sha before the reload (rows inserted above = its new index)
    char error[512];
};
// (Re)loads from the top: the first `want` commits (at least one page) of `rev`.
void feed_load(HistFeed* f, const char* repo, const char* rev, u32 want);
// Search: up to 1000 commits of `rev` matching `query` (message / author / sha), one request.
void feed_search(HistFeed* f, const char* repo, const char* rev, const char* query);
void feed_more(HistFeed* f);    // the next page, unless loading / complete / a search
void feed_reset(HistFeed* f);   // forget everything (repository switch); a request in flight is dropped
bool feed_is(const HistFeed* f, const char* repo, const char* rev, const char* query);

// ---- detail pane (history_detail.cpp) -----------------------------------------------------------------------------

struct HistDetailView {
    HistDetail* detail;         // loaded (null: none / loading)
    char want[72];              // requested commit / stash sha
    bool want_stash;
    u32 want_stash_index;
    char repo[1024];
    u32 token;
    bool loading;
    char error[1024];
    // files + diff
    FileListState files;
    i32 diff_file;              // file the diff is of (-1 none)
    DiffFile* diff;
    u32 diff_token;
    bool diff_loading, show_anyway, diff_ws;
    char diff_error[1024];
    DiffViewState dv;
    // parent links: selects a commit in the owner's list; false when it isn't loaded there
    bool (*select_commit)(const char* sha);
};
void hist_view_show_commit(HistDetailView* v, const char* repo, const char* sha);
void hist_view_show_stash(HistDetailView* v, const char* repo, u32 index, const char* sha);
void hist_view_clear(HistDetailView* v);
void hist_view_select_file(HistDetailView* v, u32 file);    // select + load its diff
void hist_view_draw(HistDetailView* v);         // fills the available region
void hist_view_free(HistDetailView* v);

// ---- commit menu + dialogs (history_actions.cpp) --------------------------------------------------------------------

struct HistMenuCtx {
    const GitLog* log;
    const GitCommit* c;
    bool on_head;               // reachable from HEAD (history list, compare "ahead"): revert / reset make sense
    bool unpushed;
};
void history_commit_menu(const HistMenuCtx* m);     // body of a commit's context menu (inside BeginPopup)
void history_run_op(const HistOp* op);              // as a write task; failures end in the error dialog
// Confirm, then run.
void history_confirm_op(const HistOp* op, const char* title, const char* text, const char* button, bool danger);
bool history_ops_blocked();                         // an operation (merge / rebase / ...) is in progress
// A notice strip at the top of the History sidebar ("Copied 1 commit to main"), until closed.
void history_notice(const char* text);
void history_notice_draw();
// Dev hooks (--view): open a dialog of the selected commit by name.
void history_dev_dialog(const char* name, const GitLog* log, const GitCommit* c);

// ---- history (view_history.cpp) ---------------------------------------------------------------------------------------
bool history_is_unpushed(const char* sha);          // in the snapshot's unpushed set
void history_dev_steps();                           // pending --view steps (called by both sidebars)

// ---- compare (view_compare.cpp) ---------------------------------------------------------------------------------------
void compare_open(const char* branch);              // History tab in compare mode against `branch` (null = pick one)
void compare_close();
bool compare_dev_step(const char* step);            // --view "compare-ahead", "compare-row:N", ...; false = not ready
