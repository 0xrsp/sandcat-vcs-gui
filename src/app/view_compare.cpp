// Compare-to-branch mode of the History tab (Ctrl+Shift+B): pick a branch, see the commits the current branch is
// behind (on the other branch only) and ahead (on the current branch only), their details / diffs, and merge /
// squash-merge / rebase with a confirmation. Conflicts end in the repository state (Changes tab).
#include "app/app.h"
#include "app/commit_list.h"
#include "app/filter_list.h"
#include "app/history.h"
#include "app/repo.h"
#include "app/tasks.h"
#include "app/views.h"
#include "app/widgets.h"
#include "git/refs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum CompareTab : u8 { CMP_BEHIND, CMP_AHEAD };

static bool s_active;
static char s_repo[1024];
static char s_branch[256];              // compared branch ("" = none chosen yet)
static bool s_remote;                   // ... is a remote branch
static char s_cur_sha[72], s_other_sha[72];     // what the lists / counts are of
static u32 s_ahead, s_behind;
static bool s_counts_loaded;
static u32 s_counts_token;
static char s_error[512];
static u8 s_tab = CMP_BEHIND;
static HistFeed s_feeds[2];
static CommitListState s_lists[2] = { { -1 }, { -1 } };
static char s_sel[72];
static HistDetailView s_view = { .diff_file = -1 };
static FilterListState s_picker;
static bool s_open_picker;
static Vec<u32> s_pick_rows;            // branch indices into the snapshot's refs, by section

bool compare_active() { return s_active && !g_app.demo && app_has_repo(); }

void compare_close() {
    s_active = false;
    s_branch[0] = s_cur_sha[0] = s_other_sha[0] = s_sel[0] = 0;
    s_counts_loaded = false;
    ++s_counts_token;
    for (HistFeed& f : s_feeds) feed_reset(&f);
    for (CommitListState& l : s_lists) l = { -1 };
    hist_view_clear(&s_view);
}

void compare_open(const char* branch) {
    g_app.tab = TAB_HISTORY;
    s_active = true;
    if (const char* r = repo_path()) snprintf(s_repo, sizeof(s_repo), "%s", r);
    if (!branch || !branch[0]) {
        s_open_picker = true;
        return;
    }
    const RepoSnap* s = repo_snap();
    const bool local = s && git_refs_find(&s->refs, branch, false) != ~0u;
    compare_close();
    s_active = true;
    snprintf(s_branch, sizeof(s_branch), "%s", branch);
    s_remote = !local;
    s_tab = CMP_BEHIND;
}

void cmd_compare_branch() {
    if (!app_has_repo() || g_app.demo) return;
    compare_open(nullptr);
}

// ---- loading ------------------------------------------------------------------------------------------------------

namespace {
struct CompareCountReq {
    u32 token;
    char repo[1024];
    char a[72], b[72];
    u32 ahead, behind;
};
}  // namespace

static void counts_work(TaskCtx* t) {
    CompareCountReq* r = (CompareCountReq*)t->user;
    t->ok = git_ahead_behind(r->repo, r->a, r->b, &r->ahead, &r->behind, &t->err);
}

static void counts_done(TaskCtx* t) {
    CompareCountReq* r = (CompareCountReq*)t->user;
    if (r->token == s_counts_token) {
        if (t->ok) {
            s_ahead = r->ahead;
            s_behind = r->behind;
            s_counts_loaded = true;
            s_error[0] = 0;
        } else if (!task_was_cancelled(t)) {
            snprintf(s_error, sizeof(s_error), "%s", t->err.msg);
        }
    }
    free(r);
}

static const GitBranch* other_branch(const RepoSnap* s) {
    const u32 i = git_refs_find(&s->refs, s_branch, s_remote);
    return i == ~0u ? nullptr : &s->refs.branches.data[i];
}

// Reloads counts and both lists when either tip moved.
static void sync(const RepoSnap* s) {
    const char* repo = repo_path();
    if (!repo || strcmp(repo, s_repo) != 0) {       // another repository: back to its history
        compare_close();
        return;
    }
    if (!s || !s_branch[0]) return;
    const GitBranch* b = other_branch(s);
    const char* cur = git_status_str(&s->status, s->status.branch_oid);
    if (!b || s->status.initial || !cur[0]) return;
    const char* other = git_refs_str(&s->refs, b->sha);
    if (!strcmp(cur, s_cur_sha) && !strcmp(other, s_other_sha)) return;
    snprintf(s_cur_sha, sizeof(s_cur_sha), "%s", cur);
    snprintf(s_other_sha, sizeof(s_other_sha), "%s", other);
    CompareCountReq* r = (CompareCountReq*)calloc(1, sizeof(CompareCountReq));
    if (r) {
        r->token = ++s_counts_token;
        snprintf(r->repo, sizeof(r->repo), "%s", repo);
        snprintf(r->a, sizeof(r->a), "%s", cur);
        snprintf(r->b, sizeof(r->b), "%s", other);
        const TaskDesc d = { "Comparing branches", repo, TASK_READ, counts_work, counts_done, r };
        if (!task_start(&d)) free(r);
    }
    char range[160];
    snprintf(range, sizeof(range), "%s..%s", cur, other);
    feed_load(&s_feeds[CMP_BEHIND], repo, range, HIST_FIRST_PAGE);
    snprintf(range, sizeof(range), "%s..%s", other, cur);
    feed_load(&s_feeds[CMP_AHEAD], repo, range, HIST_FIRST_PAGE);
}

static void select_row(i32 row, bool scroll) {
    HistFeed* f = &s_feeds[s_tab];
    CommitListState* l = &s_lists[s_tab];
    l->selected = row;
    if (scroll) l->scroll_to_selected = true;
    if (row >= 0 && (u32)row < hist_list_count(&f->list)) {
        snprintf(s_sel, sizeof(s_sel), "%s", hist_list_sha(&f->list, (u32)row));
        hist_view_show_commit(&s_view, repo_path(), s_sel);
    }
}

static bool select_sha(const char* sha) {
    for (u8 t = 0; t < 2; ++t) {
        const i32 row = hist_list_find(&s_feeds[t].list, sha);
        if (row < 0) continue;
        s_tab = t;
        select_row(row, true);
        return true;
    }
    return false;
}

// ---- sidebar ------------------------------------------------------------------------------------------------------

static void pick_item(void*, u32 i, FilterListItem* out) {
    const RepoSnap* s = repo_snap();
    const GitBranch& b = s->refs.branches.data[s_pick_rows.data[i]];
    static char ago[64];
    out->label = git_refs_str(&s->refs, b.name);
    out->detail = ui_time_ago(b.committer_time, ago, sizeof(ago));
    out->section = b.remote_branch ? 1 : 0;
    out->icon = ICON_BRANCH;
    out->current = !b.remote_branch && !strcmp(git_refs_str(&s->refs, b.name), s_branch);
}

static void picker_row(const RepoSnap* s) {
    // One header strip (theme_header_height, like the history filter row): branch picker + close.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 pad = ui_px(4);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight(), strip = theme_header_height();
    const f32 xs = h;   // close button
    const f32 top = floorf((strip - h) * 0.5f);
    const ImVec2 b0(a.x + pad, a.y + top), b1(a.x + w - pad - xs - ui_px(4), a.y + top + h);
    ImGui::SetCursorScreenPos(b0);
    const bool clicked = ImGui::InvisibleButton("##cmp_pick", ImVec2(b1.x - b0.x, h));
    const bool hov = ImGui::IsItemHovered();
    const bool open = ImGui::IsPopupOpen("##cmp_branches");
    const f32 r = ImGui::GetStyle().FrameRounding;
    dl->AddRectFilled(b0, b1, ui_col(open || hov ? g_pal.container_high : g_pal.container), r);
    dl->AddRect(b0, b1, ui_col(open ? g_pal.primary : g_pal.outline), r, 1.0f);
    const f32 is = ui_px(12), ty = floorf(b0.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
    ui_icon(dl, ICON_BRANCH, ImVec2(floorf(b0.x + ui_px(6) + is * 0.5f), floorf(b0.y + h * 0.5f)), is, ui_col(g_pal.on_surface_variant));
    f32 x = b0.x + ui_px(6) + is + ui_px(6);
    if (s_branch[0]) {
        const char* pre = "Compare to ";
        dl->AddText(ImVec2(x, ty), ui_col(g_pal.on_surface_variant), pre);
        x += ImGui::CalcTextSize(pre).x;
        ImGui::PushFont(g_fonts.medium, 0.0f);
        ui_text_ellipsis(dl, ImVec2(x, ty), b1.x - ui_px(20) - x, s_branch, ui_col(g_pal.on_surface));
        ImGui::PopFont();
    } else {
        ui_text_ellipsis(dl, ImVec2(x, ty), b1.x - ui_px(20) - x, "Select a branch to compare\xE2\x80\xA6", ui_col(g_pal.on_surface_variant));
    }
    ui_icon(dl, ICON_CHEVRON_DOWN, ImVec2(floorf(b1.x - ui_px(10)), floorf(b0.y + h * 0.5f)), ui_px(10), ui_col(g_pal.on_surface_variant));
    if ((clicked || s_open_picker) && s) {
        s_open_picker = false;
        filter_list_reset(&s_picker);
        ImGui::OpenPopup("##cmp_branches");
    }
    // Close: back to the history.
    ImGui::SetCursorScreenPos(ImVec2(b1.x + ui_px(4), b0.y));
    if (ImGui::InvisibleButton("##cmp_close", ImVec2(xs, h))) compare_close();
    const bool xh = ImGui::IsItemHovered();
    if (xh) {
        dl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.08f)), r);
        ImGui::SetTooltip("Back to the history");
    }
    ui_icon(dl, ICON_X, ImVec2(floorf(b1.x + ui_px(4) + xs * 0.5f), floorf(b0.y + h * 0.5f)), ui_px(10),
            ui_col(xh ? g_pal.on_surface : g_pal.on_surface_variant));

    if (s && filter_list_begin_popup("##cmp_branches", ImVec2(b0.x, b1.y + ui_px(3)))) {
        s_pick_rows.count = 0;
        const char* cur = repo_branch_name(s);
        for (u8 sec = 0; sec < 2; ++sec)
            for (u32 i = 0; i < s->refs.branches.count; ++i) {
                const GitBranch& br = s->refs.branches.data[i];
                if (br.remote_branch != (sec == 1) || (!br.remote_branch && !strcmp(git_refs_str(&s->refs, br.name), cur))) continue;
                vec_push(&s_pick_rows, i);
            }
        static const char* const sections[] = { "Branches", "Remote branches" };
        const FilterListDesc d = { s_pick_rows.count, pick_item, nullptr, sections, 2, "Filter branches",
                                   "No other branches to compare with.", 0.0f };
        const i32 pick = filter_list_draw("##cmp_list", &s_picker, &d, fmaxf(ui_px(320), b1.x - b0.x));
        if (pick >= 0) {
            ImGui::CloseCurrentPopup();
            compare_open(git_refs_str(&s->refs, s->refs.branches.data[s_pick_rows.data[pick]].name));
        }
        filter_list_end_popup();
    }
    const f32 y = a.y + strip;
    dl->AddRectFilled(ImVec2(a.x, y - 1.0f), ImVec2(a.x + w, y), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::SetCursorScreenPos(ImVec2(a.x, y));
    ImGui::Dummy(ImVec2(w, 0.0f));          // an item at the new cursor (ImGui boundary rule), then exactly there
    ImGui::SetCursorScreenPos(ImVec2(a.x, y));
}

static void row_get(void*, u32 i, CommitListItem* out) {
    const HistList* l = &s_feeds[s_tab].list;
    out->log = hist_list_log(l, i);
    out->commit = hist_list_commit(l, i);
    out->unpushed = out->commit && history_is_unpushed(git_log_str(out->log, out->commit->sha));
}

static void row_menu(void*, u32 i) {
    const HistList* l = &s_feeds[s_tab].list;
    HistMenuCtx m = {};
    m.log = hist_list_log(l, i);
    m.c = hist_list_commit(l, i);
    if (!m.c) return;
    m.on_head = s_tab == CMP_AHEAD;
    m.unpushed = history_is_unpushed(git_log_str(m.log, m.c->sha));
    history_commit_menu(&m);
}

// Merge / squash / rebase confirmation with what it will do.
static void confirm(const RepoSnap* s, u8 kind) {
    char esc[300];      // the title is shown up to a "##"
    const char* cur = s->status.detached ? "HEAD" : ui_label_esc(repo_branch_name(s), esc, sizeof(esc));
    HistOp op = {};
    op.kind = kind;
    snprintf(op.name, sizeof(op.name), "%s", s_branch);
    char title[300], text[900];
    const char* plural = s_behind == 1 ? "" : "s";
    if (kind == HOP_MERGE) {
        snprintf(title, sizeof(title), "Merge into %s", cur);
        snprintf(text, sizeof(text), "Merge %u commit%s from %s into %s? If the changes conflict, you resolve them in the Changes tab.",
                 s_behind, plural, s_branch, cur);
        history_confirm_op(&op, title, text, "Merge", false);
    } else if (kind == HOP_SQUASH) {
        snprintf(title, sizeof(title), "Squash and merge into %s", cur);
        snprintf(text, sizeof(text), "The changes of the %u commit%s from %s are staged on %s as one change, which you then commit in "
                                     "the Changes tab.", s_behind, plural, s_branch, cur);
        history_confirm_op(&op, title, text, "Squash and merge", false);
    } else {
        // More commits ahead of the other branch than ahead of the upstream: some of the replayed ones are pushed.
        const bool pushed = s->status.upstream && s_ahead > (s->status.has_ab ? s->status.ahead : 0);
        char esc_b[300];
        snprintf(title, sizeof(title), "Rebase %s onto %s", cur, ui_label_esc(s_branch, esc_b, sizeof(esc_b)));
        snprintf(text, sizeof(text), "The %u commit%s of %s that %s doesn't have %s replayed on top of %s. This rewrites the history of "
                                     "%s%s", s_ahead, s_ahead == 1 ? "" : "s", cur, s_branch, s_ahead == 1 ? "is" : "are", s_branch, cur,
                 pushed ? ": its pushed commits change, so pushing afterwards needs a force push." : ".");
        history_confirm_op(&op, title, text, "Rebase", pushed);
    }
}

static void merge_text(const RepoSnap* s, char* text, u32 cap) {
    const char* cur = s->status.detached ? "HEAD" : repo_branch_name(s);
    if (!s_counts_loaded) snprintf(text, cap, "Comparing\xE2\x80\xA6");
    else if (s_behind) snprintf(text, cap, "This will merge %u commit%s from %s into %s.", s_behind, s_behind == 1 ? "" : "s", s_branch, cur);
    else snprintf(text, cap, "%s is up to date with all commits from %s.", cur, s_branch);
}

static f32 merge_pad() { return theme_section_pad(); }
static f32 merge_pad_y() { return ui_px(6); }
static f32 merge_gap() { return ui_px(4); }

static f32 merge_box_height(const char* text, f32 w) {
    const f32 text_h = ImGui::CalcTextSize(text, nullptr, false, w - merge_pad() * 2.0f).y;
    return floorf(merge_pad_y() * 2.0f + text_h + merge_gap() + ImGui::GetFrameHeight() + ui_px(2) + merge_gap() + ImGui::GetFrameHeight());
}

// The bottom box: what a merge does, "Merge into <current>", then squash / rebase as smaller buttons.
static void merge_box(const RepoSnap* s, const char* text, f32 h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, pad = merge_pad(), gap = merge_gap();
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.025f));
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    const char* cur = s->status.detached ? "HEAD" : repo_branch_name(s);
    f32 y = a.y + merge_pad_y();
    const f32 text_h = ImGui::CalcTextSize(text, nullptr, false, w - pad * 2.0f).y;
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(a.x + pad, y), ui_col(g_pal.on_surface_variant), text, nullptr, w - pad * 2.0f);
    y += text_h + gap;
    const bool can = s_counts_loaded && !s->status.detached && !history_ops_blocked() && s_behind;
    char label[300];
    char esc[300];
    snprintf(label, sizeof(label), "Merge into %s", ui_label_esc(cur, esc, sizeof(esc)));
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, y));
    ImGui::BeginDisabled(!can);
    theme_primary_push();
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 bh = ImGui::GetFrameHeight() + ui_px(2);
    const bool merge = ImGui::Button(label, ImVec2(w - pad * 2.0f, bh));
    ImGui::PopFont();
    theme_primary_pop();
    y += bh + gap;
    // Two equal outlined buttons.
    const f32 half = floorf((w - pad * 2.0f - gap) * 0.5f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme_mix(g_pal.card, g_pal.on_surface, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme_mix(g_pal.card, g_pal.on_surface, 0.14f));
    ImGui::PushStyleColor(ImGuiCol_Border, g_pal.outline);
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, y));
    const bool squash = ImGui::Button("Squash and merge", ImVec2(half, ImGui::GetFrameHeight()));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Stage the changes of %s on %s as one change to commit", s_branch, cur);
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad + half + gap, y));
    const bool rebase = ImGui::Button("Rebase\xE2\x80\xA6", ImVec2(half, ImGui::GetFrameHeight()));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Rebase %s onto %s", cur, s_branch);
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if (merge) confirm(s, HOP_MERGE);
    if (squash) confirm(s, HOP_SQUASH);
    if (rebase) confirm(s, HOP_REBASE);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(w, 0.0f));
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
}
void compare_sidebar() {
    const RepoSnap* s = repo_snap();
    sync(s);
    if (!s_active) return;
    if (g_app.find_requested) {     // Ctrl+F: the branch filter
        g_app.find_requested = false;
        s_open_picker = true;
    }
    history_notice_draw();
    picker_row(s);
    history_dev_steps();
    if (!s || !s_branch[0]) {
        ui_empty_state(ICON_BRANCH, "Compare branches", "Choose a branch to see the commits it has that yours doesn't, and the other way round.",
                       nullptr, 0);
        return;
    }
    if (!other_branch(s)) {
        ui_empty_state(ICON_WARN, "Branch not found", "The branch was deleted or renamed.", nullptr, 0);
        return;
    }
    const char* labels[] = { "Behind", "Ahead" };
    const u32 counts[] = { s_counts_loaded ? s_behind : 0, s_counts_loaded ? s_ahead : 0 };
    u8 tab = s_tab;
    if (ui_tabs("##cmp_tabs", labels, counts, 2, &tab)) {
        s_tab = tab;
        const HistFeed* f = &s_feeds[s_tab];
        const i32 row = hist_list_find(&f->list, s_sel);
        if (row >= 0) s_lists[s_tab].selected = row;
        else if (hist_list_count(&f->list)) select_row(s_lists[s_tab].selected >= 0 ? s_lists[s_tab].selected : 0, true);
    }
    HistFeed* f = &s_feeds[s_tab];
    CommitListState* l = &s_lists[s_tab];
    if (f->adopted) {
        f->adopted = false;
        const i32 row = hist_list_find(&f->list, s_sel);
        l->selected = row;
        if (row < 0 && hist_list_count(&f->list) && !s_sel[0]) select_row(0, false);
    }
    const char* cur = s->status.detached ? "HEAD" : repo_branch_name(s);
    char empty[600];
    const char* empty_text = empty;
    if (f->error[0]) snprintf(empty, sizeof(empty), "%s", f->error);
    else if (!f->loaded) empty_text = "Loading\xE2\x80\xA6";
    else if (s_tab == CMP_BEHIND) snprintf(empty, sizeof(empty), "%s has no commits that %s doesn't have.", s_branch, cur);
    else snprintf(empty, sizeof(empty), "%s has no commits that %s doesn't have.", cur, s_branch);
    if (s_error[0]) snprintf(empty, sizeof(empty), "%s", s_error), empty_text = empty;

    char mtext[700];
    merge_text(s, mtext, sizeof(mtext));
    const f32 box_h = merge_box_height(mtext, ImGui::GetContentRegionAvail().x);
    CommitListDesc d = {};
    d.count = hist_list_count(&f->list);
    d.get = row_get;
    d.context_menu = row_menu;
    d.empty_text = empty_text;
    d.loading_more = f->loading && !f->reloading;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const CommitListResult r = commit_list_draw(s_tab ? "##cmp_ahead" : "##cmp_behind", &d, l, ImVec2(avail.x, fmaxf(avail.y - box_h, 1.0f)));
    if (r.selection_changed) select_row(l->selected, false);
    if (r.near_end) feed_more(f);
    merge_box(s, mtext, box_h);
}

void compare_content() {
    const RepoSnap* s = repo_snap();
    if (!s || !s_branch[0]) {
        ui_empty_state(ICON_BRANCH, "No branch selected", "Pick a branch at the top of the sidebar.", nullptr, 0);
        return;
    }
    if (!s_sel[0]) {
        char text[700];
        const char* cur = s->status.detached ? "HEAD" : repo_branch_name(s);
        if (s_counts_loaded)
            snprintf(text, sizeof(text), "%s is %u commit%s behind and %u commit%s ahead of %s.", cur, s_behind, s_behind == 1 ? "" : "s",
                     s_ahead, s_ahead == 1 ? "" : "s", s_branch);
        else
            snprintf(text, sizeof(text), "Comparing %s with %s\xE2\x80\xA6", cur, s_branch);
        ui_empty_state(ICON_COMMIT, "No commit selected", text, nullptr, 0);
        return;
    }
    s_view.select_commit = select_sha;
    hist_view_draw(&s_view);
}

bool compare_dev_step(const char* step) {
    if (!strcmp(step, "compare-ahead")) {
        s_tab = CMP_AHEAD;
        return true;
    }
    if (!strcmp(step, "compare-picker")) {
        compare_open(nullptr);
        return true;
    }
    const HistFeed* f = &s_feeds[s_tab];
    if (!s_branch[0] || !f->loaded || f->loading || !s_counts_loaded) return false;
    if (!strncmp(step, "compare-row:", 12)) {
        const i32 row = atoi(step + 12);
        if (row >= 0 && (u32)row < hist_list_count(&f->list)) select_row(row, true);
        return true;
    }
    if (const RepoSnap* s = repo_snap()) {
        if (!strcmp(step, "compare-merge")) confirm(s, HOP_MERGE);
        if (!strcmp(step, "compare-squash")) confirm(s, HOP_SQUASH);
        if (!strcmp(step, "compare-rebase")) confirm(s, HOP_REBASE);
    }
    return true;
}
