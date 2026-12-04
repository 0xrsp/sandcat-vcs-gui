// History tab: the paged commit list of HEAD with a filter (message / author / sha), the selected commit's details
// and diff, the commit context menu (history_actions.cpp), and the --view dev hooks for screenshots.
#include "app/app.h"
#include "app/commit_list.h"
#include "app/history.h"
#include "app/repo.h"
#include "app/views.h"
#include "app/widgets.h"
#include "core/timer.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HistFeed s_feed;                 // the paged log of HEAD
static HistFeed s_search;               // filter results (one request)
static CommitListState s_list = { -1 };
static HistDetailView s_view = { .diff_file = -1 };
static char s_repo[1024];               // repository the state above is of
static u64 s_refs_sig;                  // HEAD + branches + tags the feed was loaded for
static char s_sel[72];                  // selected commit (kept across reloads by sha)
static char s_filter[256];              // filter box
static char s_query[256];               // the filter applied (debounced)
static f64 s_filter_time;
static bool s_focus_filter;

static HistShaSet s_unpushed;
static u32 s_unpushed_gen;

static char s_dev[256];                 // --view steps not applied yet
static i32 s_dev_stash = -1;            // --view stash:N: the content shows stash@{N} (F's stash view hook)

static HistFeed* cur_feed() { return s_query[0] ? &s_search : &s_feed; }

// Without any remote every commit is "unpushed": no markers then (nothing to push to yet).
bool history_is_unpushed(const char* sha) {
    const RepoSnap* s = repo_snap();
    if (!s || !s->remotes.remotes.count) return false;
    if (s->gen != s_unpushed_gen || s_unpushed.list != &s->unpushed) {
        hist_sha_set_build(&s_unpushed, &s->unpushed);
        s_unpushed_gen = s->gen;
    }
    return hist_sha_set_has(&s_unpushed, sha);
}

// HEAD, the branch and every branch / tag tip: decorations and the list change when any of them moves.
static u64 refs_signature(const RepoSnap* s) {
    u64 h = hash64_str(git_status_str(&s->status, s->status.branch_oid));
    auto mix = [&](const char* str) { h = (h ^ hash64_str(str)) * 0x100000001B3ull; };
    mix(git_status_str(&s->status, s->status.branch_head));
    for (u32 i = 0; i < s->refs.branches.count; ++i) {
        mix(git_refs_str(&s->refs, s->refs.branches.data[i].refname));
        mix(git_refs_str(&s->refs, s->refs.branches.data[i].sha));
    }
    for (u32 i = 0; i < s->tags.tags.count; ++i) {
        mix(git_tags_str(&s->tags, s->tags.tags.data[i].name));
        mix(git_tags_str(&s->tags, s->tags.tags.data[i].sha));
    }
    return h;
}

static void select_row(i32 row, bool scroll) {
    HistFeed* f = cur_feed();
    s_list.selected = row;
    if (scroll) s_list.scroll_to_selected = true;
    if (row >= 0 && (u32)row < hist_list_count(&f->list)) {
        snprintf(s_sel, sizeof(s_sel), "%s", hist_list_sha(&f->list, (u32)row));
        hist_view_show_commit(&s_view, repo_path(), s_sel);
    }
}

static bool select_sha(const char* sha) {
    const i32 row = hist_list_find(&cur_feed()->list, sha);
    if (row < 0) return false;
    select_row(row, true);
    return true;
}

static void apply_query() {
    snprintf(s_query, sizeof(s_query), "%s", s_filter);
    s_list.scroll_top = true;
    // Before the log is loaded there is no tip yet: sync() starts the search with the first load.
    if (s_query[0] && s_feed.rev[0]) feed_search(&s_search, s_feed.repo, s_feed.rev, s_query);
    else if (s_sel[0]) s_list.selected = hist_list_find(&s_feed.list, s_sel), s_list.scroll_to_selected = true;
}

// Follows the snapshot: repository switch, HEAD / refs changes (reload, keeping scroll + selection), adopted pages.
static void sync(const RepoSnap* s) {
    const char* repo = repo_path();
    if (!repo || !s) return;
    if (strcmp(repo, s_repo) != 0) {
        snprintf(s_repo, sizeof(s_repo), "%s", repo);
        feed_reset(&s_feed);
        feed_reset(&s_search);
        hist_view_clear(&s_view);
        s_sel[0] = s_filter[0] = s_query[0] = 0;
        s_refs_sig = 0;
        s_list.selected = -1;
        s_list.scroll_top = true;
    }
    const char* tip = git_status_str(&s->status, s->status.branch_oid);
    if (s->status.initial || !tip[0]) {
        if (s_feed.rev[0]) {
            feed_reset(&s_feed);
            feed_reset(&s_search);
            hist_view_clear(&s_view);
            s_sel[0] = 0;
        }
        s_refs_sig = 0;
        return;
    }
    static u32 s_sig_gen;
    static u64 s_sig;
    if (s_sig_gen != s->gen || !s_sig) {        // once per snapshot, not per frame
        s_sig_gen = s->gen;
        s_sig = refs_signature(s);
    }
    const u64 sig = s_sig;
    if (sig != s_refs_sig) {
        s_refs_sig = sig;
        // Reload as many rows as are loaded (up to a limit) so the scroll position stays meaningful.
        u32 want = hist_list_count(&s_feed.list);
        if (s_list.last_visible + 100 > want) want = s_list.last_visible + 100;
        feed_load(&s_feed, repo, tip, want);
        if (s_query[0]) feed_search(&s_search, repo, tip, s_query);
    }
    if (s_feed.adopted) {
        s_feed.adopted = false;
        if (!s_query[0]) {
            const i32 k = hist_list_find(&s_feed.list, s_feed.old_first);
            // New commits on top: scrolled down, the same commits stay in view; at the top, the new ones show.
            if (k > 0 && s_list.scroll_y > 0.0f) s_list.scroll_rows = (f32)k;
            else if (k < 0) s_list.scroll_top = true;
        }
    }
    if (s_search.adopted) {
        s_search.adopted = false;
        s_list.scroll_top = true;
    }
    // The selection follows its sha; a vanished commit (reset, rebase) gives way to the first row.
    HistFeed* f = cur_feed();
    const u32 n = hist_list_count(&f->list);
    const bool sel_ok = s_list.selected >= 0 && (u32)s_list.selected < n && !strcmp(hist_list_sha(&f->list, (u32)s_list.selected), s_sel);
    if (!sel_ok && f->loaded && !f->reloading) {
        const i32 row = hist_list_find(&f->list, s_sel);
        if (row >= 0) s_list.selected = row;
        else if ((!s_query[0] || !s_sel[0]) && n) select_row(0, false);    // a filter keeps showing the selected commit
        else s_list.selected = -1;
    }
}

// ---- dev hooks (--view) -------------------------------------------------------------------------------------------------

void history_dev_view(const char* spec) {
    snprintf(s_dev, sizeof(s_dev), "%s", spec ? spec : "");
    if (s_dev[0]) g_app.tab = TAB_HISTORY;
}

bool history_dev_pending() { return s_dev[0] != 0; }

// Applies --view steps in order ("row:N", "menu", "filter:text", "dialog:name", "file:N", "compare:branch", ...);
// a step whose data isn't loaded yet waits for a later frame. Runs from both sidebars (history / compare).
void history_dev_steps() {
    while (s_dev[0]) {
        char step[128];
        const char* comma = strchr(s_dev, ',');
        const u32 len = comma ? (u32)(comma - s_dev) : (u32)strlen(s_dev);
        snprintf(step, sizeof(step), "%.*s", (int)len, s_dev);
        HistFeed* f = cur_feed();
        const bool ready = f->loaded && !f->loading;
        bool done = true;
        if (!strcmp(step, "history")) {
            g_app.tab = TAB_HISTORY;
        } else if (!strncmp(step, "row:", 4)) {
            const u32 row = (u32)atoi(step + 4);
            if (!ready || hist_list_count(&f->list) <= row) done = ready && f->list.complete;
            else select_row((i32)row, true);
        } else if (!strcmp(step, "end")) {      // End key; repeated steps wait for the next page each
            static u32 s_dev_end_count;
            const u32 n = hist_list_count(&f->list);
            if (!ready || (n == s_dev_end_count && !f->list.complete)) {
                done = false;
            } else {
                select_row((i32)n - 1, true);
                s_dev_end_count = n;
            }
        } else if (!strncmp(step, "filter:", 7)) {
            if (!s_feed.loaded) {
                done = false;
            } else {
                snprintf(s_filter, sizeof(s_filter), "%s", step + 7);
                apply_query();
            }
        } else if (!strcmp(step, "menu") || !strncmp(step, "dialog:", 7) || !strncmp(step, "file:", 5)) {
            done = ready && s_view.detail && s_list.selected >= 0;
            if (done && step[0] == 'm') s_list.open_menu = s_list.selected, s_list.open_menu_set = true;
            if (done && step[0] == 'd')
                history_dev_dialog(step + 7, hist_list_log(&f->list, (u32)s_list.selected), hist_list_commit(&f->list, (u32)s_list.selected));
            if (done && step[0] == 'f') hist_view_select_file(&s_view, (u32)atoi(step + 5));
        } else if (!strncmp(step, "run:", 4)) {        // run an operation on the selected commit (temp repos only)
            done = ready && s_list.selected >= 0;
            if (done) {
                HistOp op = {};
                snprintf(op.sha, sizeof(op.sha), "%s", s_sel);
                if (!strcmp(step + 4, "revert")) op.kind = HOP_REVERT;
                else if (!strncmp(step + 4, "tag=", 4)) op.kind = HOP_CREATE_TAG, snprintf(op.name, sizeof(op.name), "%s", step + 8);
                else done = false, s_dev[0] = 0;
                if (done) history_run_op(&op);
            }
        } else if (!strncmp(step, "stash:", 6)) {
            s_dev_stash = atoi(step + 6);       // the content shows that stash through history_stash_view
        } else if (!strncmp(step, "compare:", 8)) {
            if (!ready) done = false;
            else compare_open(step + 8);
        } else if (!strncmp(step, "compare-", 8)) {
            done = compare_dev_step(step);
        }
        if (!done) return;
        memmove(s_dev, s_dev + len + (comma ? 1 : 0), strlen(s_dev + len + (comma ? 1 : 0)) + 1);
    }
}

// ---- views ------------------------------------------------------------------------------------------------------------

static void row_get(void*, u32 i, CommitListItem* out) {
    const HistList* l = &cur_feed()->list;
    out->log = hist_list_log(l, i);
    out->commit = hist_list_commit(l, i);
    out->unpushed = out->commit && history_is_unpushed(git_log_str(out->log, out->commit->sha));
}

static void row_menu(void*, u32 i) {
    const HistList* l = &cur_feed()->list;
    HistMenuCtx m = {};
    m.log = hist_list_log(l, i);
    m.c = hist_list_commit(l, i);
    if (!m.c) return;
    m.on_head = true;
    m.unpushed = history_is_unpushed(git_log_str(m.log, m.c->sha));
    history_commit_menu(&m);
}

// One header strip (theme_header_height): the filter box and "Compare…".
static void filter_row() {
    const f32 pad = ui_px(4), h = theme_header_height();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + floorf((h - ImGui::GetFrameHeight()) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(pad, 0));
    const char* label = "Compare\xE2\x80\xA6";
    const f32 bw = theme_tool_button_width(label);
    if (s_focus_filter) {
        ImGui::SetKeyboardFocusHere();
        s_focus_filter = false;
    }
    ImGui::SetNextItemWidth(w - pad * 3.0f - bw);
    if (ImGui::InputTextWithHint("##hist_filter", "Filter commits", s_filter, sizeof(s_filter), ImGuiInputTextFlags_EscapeClearsAll))
        s_filter_time = timer_now();
    if (ImGui::IsItemActive() && (ImGui::IsKeyPressed(ImGuiKey_DownArrow, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)))
        s_list.take_focus = true;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Message, author name / email or SHA (Ctrl+F)");
    ImGui::SameLine();
    if (theme_tool_button(label)) cmd_compare_branch();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Compare the current branch with another one (Ctrl+Shift+B)");
    ImGui::PopStyleVar();
    const f32 y = a.y + h;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x, y - 1.0f), ImVec2(a.x + w, y), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::SetCursorScreenPos(ImVec2(a.x, y));
    ImGui::Dummy(ImVec2(w, 0.0f));          // an item at the new cursor (ImGui boundary rule), then exactly there
    ImGui::SetCursorScreenPos(ImVec2(a.x, y));
    // Debounced: the search runs once typing pauses (clearing applies at once).
    if (strcmp(s_filter, s_query) != 0 && (!s_filter[0] || timer_now() - s_filter_time >= 0.3)) apply_query();
}

void history_sidebar() {
    const RepoSnap* s = repo_snap();
    sync(s);
    if (g_app.find_requested) {
        g_app.find_requested = false;
        s_focus_filter = true;
    }
    history_notice_draw();
    filter_row();
    history_dev_steps();

    HistFeed* f = cur_feed();
    const bool unborn = s && (s->status.initial || !s->status.branch_oid);
    char empty[400];
    const char* empty_text = nullptr;
    if (g_app.demo) empty_text = "The demo has no history.";
    else if (!s) empty_text = "Loading\xE2\x80\xA6";
    else if (unborn) empty_text = "No commits yet.";
    else if (f->error[0] && !hist_list_count(&f->list)) snprintf(empty, sizeof(empty), "%s", f->error), empty_text = empty;
    else if (!f->loaded) empty_text = s_query[0] ? "Searching\xE2\x80\xA6" : "Loading history\xE2\x80\xA6";
    else if (s_query[0]) snprintf(empty, sizeof(empty), "No commits match \xE2\x80\x9C%s\xE2\x80\x9D.", s_query), empty_text = empty;
    else empty_text = "No commits.";
    CommitListDesc d = {};
    d.count = unborn ? 0 : hist_list_count(&f->list);
    d.get = row_get;
    d.context_menu = row_menu;
    d.empty_text = empty_text;
    d.loading_more = f == &s_feed && f->loading && !f->reloading;
    d.highlight = s_query;
    const CommitListResult r = commit_list_draw("##history", &d, &s_list, ImGui::GetContentRegionAvail());
    if (r.selection_changed) select_row(s_list.selected, false);
    if (r.up_from_top) s_focus_filter = true;
    if (r.near_end && f == &s_feed) feed_more(&s_feed);
}

void history_content() {
    const RepoSnap* s = repo_snap();
    if (!s) {
        if (g_app.demo) ui_empty_state(ICON_COMMIT, "No commit selected", "Open a repository to see its history.", nullptr, 0);
        else ui_empty_state(ICON_COMMIT, "Loading\xE2\x80\xA6", nullptr, nullptr, 0);
        return;
    }
    if (s->status.initial) {
        ui_empty_state(ICON_COMMIT, "No commits yet", "Commits you make on this branch show up here.", nullptr, 0);
        return;
    }
    if (s_dev_stash >= 0 && (u32)s_dev_stash < s->stashes.entries.count) {
        const GitStashEntry& e = s->stashes.entries.data[s_dev_stash];
        history_stash_view(e.index, git_stash_str(&s->stashes, e.sha));
        return;
    }
    s_view.select_commit = select_sha;
    hist_view_draw(&s_view);
}
