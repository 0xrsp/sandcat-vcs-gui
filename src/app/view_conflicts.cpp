// Conflicts view: shown instead of the diff while a merge / rebase / cherry-pick / revert is in progress or a stash
// restore left conflicted files. Lists the conflicted files with their kind and remaining conflict markers, per file
// "Use the version from <branch>" (names from conflicts_logic.h: they swap in a rebase), open in editor, mark
// resolved; continue (merges: editable message) / skip / abort. Plus the in-progress banner.
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/conflicts_logic.h"
#include "app/modal.h"
#include "app/views.h"
#include "app/widgets.h"
#include "imgui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u32 s_gen;                       // snapshot the cached parts below belong to
static ConflictNames s_names;
static char s_repo[1024];
// Marker counts of the conflicted files (by path), loaded per snapshot.
static Vec<char> s_mark_text;
static Vec<u32> s_mark_path, s_mark_count;
static u32 s_mark_seq;
static bool s_marks_loading;
// Merge message box, prefilled once per merge head.
static char s_msg[16384];
static char s_msg_head[72];
static u32 s_task;                      // a conflict write task in flight
static bool s_confirm_abort;
static UiRepoBind s_abort_repo;         // the repository the abort confirmation is of

static void abort_open() {
    ui_repo_bind(&s_abort_repo);
    s_confirm_abort = true;
}

static bool op_active(const RepoSnap* s) {
    const u8 op = s->state.op;
    return op == GIT_OP_MERGE || op == GIT_OP_REBASE || op == GIT_OP_CHERRY_PICK || op == GIT_OP_REVERT || op == GIT_OP_AM;
}

bool conflicts_resolving() {
    const RepoSnap* s = repo_snap();
    return s && (op_active(s) || s->status.conflicted);
}

bool conflicts_active() {
    const RepoSnap* s = repo_snap();
    if (!s || stash_view_active() || g_app.tab != TAB_CHANGES) return false;
    if (!op_active(s) && !s->status.conflicted) return false;
    if (changes_file_picked()) {
        const ChgSet* set = changes_set();
        const i32 i = changes_selected();
        if (set && i >= 0 && !set->files.data[i].conflicted) return false;
    }
    return true;
}

void conflicts_show() {
    changes_file_picked_clear();
    stash_view_set(false);
    g_app.tab = TAB_CHANGES;
}

// ---- markers ------------------------------------------------------------------------------------------------------

namespace {
struct ConflictMarksReq {
    u32 seq;
    char repo[1024];
    Vec<char> text;
    Vec<u32> paths;
    Vec<u32> counts;
};
}  // namespace

static void marks_work(TaskCtx* t) {
    ConflictMarksReq* r = (ConflictMarksReq*)t->user;
    Vec<const char*> list = {};
    for (u32 i = 0; i < r->paths.count; ++i) vec_push(&list, git_text_get(&r->text, r->paths.data[i]));
    if (vec_reserve(&r->counts, list.count)) {
        r->counts.count = list.count;
        conflict_markers_run(r->repo, list.data, list.count, r->counts.data);
    }
    vec_free(&list);
    t->ok = true;
}

static void marks_done(TaskCtx* t) {
    ConflictMarksReq* r = (ConflictMarksReq*)t->user;
    if (r->seq == s_mark_seq) {
        s_marks_loading = false;
        vec_free(&s_mark_text);
        vec_free(&s_mark_path);
        vec_free(&s_mark_count);
        s_mark_text = r->text;
        s_mark_path = r->paths;
        s_mark_count = r->counts;
        r->text = {};
        r->paths = {};
        r->counts = {};
    }
    vec_free(&r->text);
    vec_free(&r->paths);
    vec_free(&r->counts);
    free(r);
}

// ~0u = unknown (loading / unreadable).
static u32 markers_of(const char* path) {
    for (u32 i = 0; i < s_mark_path.count && i < s_mark_count.count; ++i)
        if (!strcmp(git_text_get(&s_mark_text, s_mark_path.data[i]), path)) return s_mark_count.data[i];
    return ~0u;
}

static bool is_delete_kind(u8 k) { return k == GCK_DELETED_BY_US || k == GCK_DELETED_BY_THEM || k == GCK_BOTH_DELETED; }

// Follow the snapshot: side names, marker counts, the merge message.
static void sync(const RepoSnap* s) {
    if (s->gen == s_gen && repo_path() && !strcmp(repo_path(), s_repo)) return;
    s_gen = s->gen;
    snprintf(s_repo, sizeof(s_repo), "%s", repo_path() ? repo_path() : "");
    conflict_names(&s->state, &s->status, &s->refs, &s_names);
    if (s->state.op == GIT_OP_MERGE) {
        const char* head = git_state_str(&s->state, s->state.head);
        if (strcmp(head, s_msg_head) != 0) {
            snprintf(s_msg_head, sizeof(s_msg_head), "%s", head);
            conflict_merge_message(git_state_str(&s->state, s->state.message), s_msg, sizeof(s_msg));
        }
    } else {
        s_msg_head[0] = 0;
    }
    if (!s->status.conflicted) {
        s_mark_path.count = s_mark_count.count = 0;
        return;
    }
    ConflictMarksReq* r = (ConflictMarksReq*)calloc(1, sizeof(ConflictMarksReq));
    if (!r) return;
    r->seq = ++s_mark_seq;
    snprintf(r->repo, sizeof(r->repo), "%s", s_repo);
    for (u32 i = 0; i < s->status.entries.count; ++i) {
        const GitStatusEntry& e = s->status.entries.data[i];
        if (e.kind == GSK_UNMERGED && !is_delete_kind(e.conflict)) vec_push(&r->paths, git_text_add_str(&r->text, git_status_str(&s->status, e.path)));
    }
    const TaskDesc d = { "Counting conflicts", s_repo, TASK_READ, marks_work, marks_done, r };
    if (task_start(&d)) {
        s_marks_loading = true;
    } else {
        vec_free(&r->text);
        vec_free(&r->paths);
        free(r);
    }
}

// ---- actions ------------------------------------------------------------------------------------------------------

static void action_work(TaskCtx* t) {
    ConflictReq* r = (ConflictReq*)t->user;
    GitOpResult res = {};
    t->ok = conflict_run(r, &res, &t->err);
}

static void action_done(TaskCtx* t) {
    ConflictReq* r = (ConflictReq*)t->user;
    s_task = 0;
    if (!t->ok) {
        static const char* const titles[] = { "Could not use that version", "Could not use that version", "Could not mark the file resolved",
                                              "Could not continue", "Could not abort", "Could not skip" };
        changes_task_error(titles[r->action < ARRAY_COUNT(titles) ? r->action : 0], t, nullptr);
    }
    conflict_req_free(r);
    free(r);
}

static void run_action(u8 action, const char* path) {
    const RepoSnap* s = repo_snap();
    if (!s || !repo_path() || s_task) return;
    ConflictReq* r = (ConflictReq*)calloc(1, sizeof(ConflictReq));
    if (!r) return;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    r->action = action;
    r->op = s->state.op;
    if (path) conflict_req_add_path(r, path);
    if (action == CONFLICT_CONTINUE) {
        // Text conflicts without markers left count as resolved: they are staged as part of continuing.
        for (u32 i = 0; i < s->status.entries.count; ++i) {
            const GitStatusEntry& e = s->status.entries.data[i];
            const char* p = git_status_str(&s->status, e.path);
            if (e.kind == GSK_UNMERGED && !is_delete_kind(e.conflict) && markers_of(p) == 0) conflict_req_add_path(r, p);
        }
        if (s->state.op == GIT_OP_MERGE) snprintf(r->message, sizeof(r->message), "%s", s_msg);
    }
    static const char* const labels[] = { "Using a version", "Using a version", "Marking resolved", "Continuing", "Aborting", "Skipping" };
    const TaskDesc d = { labels[action], repo_path(), TASK_WRITE, action_work, action_done, r };
    s_task = task_start(&d);
    if (!s_task) {
        conflict_req_free(r);
        free(r);
    }
}

// Every conflicted file can be resolved by continuing: no markers left in text conflicts, no delete conflicts.
static bool can_continue(const RepoSnap* s) {
    if (!op_active(s) || s_marks_loading) return false;
    for (u32 i = 0; i < s->status.entries.count; ++i) {
        const GitStatusEntry& e = s->status.entries.data[i];
        if (e.kind != GSK_UNMERGED) continue;
        if (is_delete_kind(e.conflict) || markers_of(git_status_str(&s->status, e.path)) != 0) return false;
    }
    return true;
}

static void op_title(const RepoSnap* s, char* out, u32 cap) {
    const char* cur = s_names.ours;
    switch (s->state.op) {
        case GIT_OP_MERGE: snprintf(out, cap, "Merging %s into %s", s_names.theirs, cur); break;
        case GIT_OP_REBASE:
            if (s->state.total) snprintf(out, cap, "Rebasing %s onto %s (commit %u of %u)", s_names.theirs, s_names.ours, s->state.step, s->state.total);
            else snprintf(out, cap, "Rebasing %s onto %s", s_names.theirs, s_names.ours);
            break;
        case GIT_OP_CHERRY_PICK: snprintf(out, cap, "Cherry-picking %s onto %s", s_names.theirs, cur); break;
        case GIT_OP_REVERT: snprintf(out, cap, "Applying %s on %s", s_names.theirs, cur); break;
        case GIT_OP_AM:
            if (s->state.total) snprintf(out, cap, "Applying patches on %s (git am, patch %u of %u)", cur, s->state.step, s->state.total);
            else snprintf(out, cap, "Applying patches on %s (git am)", cur);
            break;
        default: snprintf(out, cap, "Restoring the stash on %s", cur); break;
    }
}

// ---- banner -----------------------------------------------------------------------------------------------------

void conflicts_banner() {
    const RepoSnap* s = repo_snap();
    if (!s) return;
    sync(s);
    char text[700], title[400];
    if (s->state.bisecting)
        ui_banner("##bisect", BANNER_INFO, "A bisect is in progress (git bisect). Finish it with \"git bisect reset\" in a terminal.", nullptr, 0, false);
    if (!op_active(s) && !s->status.conflicted) return;
    op_title(s, title, sizeof(title));
    const u32 n = s->status.conflicted;
    if (n) snprintf(text, sizeof(text), "%s: %u conflicted file%s to resolve.", title, n, n == 1 ? "" : "s");
    else snprintf(text, sizeof(text), "%s: no conflicts left.", title);
    const char* verb = conflict_op_verb(s->state.op);
    char cont[64], abort_l[64];
    snprintf(cont, sizeof(cont), "Continue %s", verb);
    snprintf(abort_l, sizeof(abort_l), "Abort %s", verb);
    // The first action is drawn as the primary one: never Abort. While the conflicts view is shown its own buttons
    // continue / abort.
    const char* actions[2];
    u32 count = 0;
    const bool showing = conflicts_active();
    if (!showing) {
        if (n) actions[count++] = "Resolve conflicts";
        else if (op_active(s)) actions[count++] = cont;
        if (op_active(s)) actions[count++] = abort_l;
    }
    const i32 r = ui_banner("##op", n ? BANNER_WARN : BANNER_INFO, text, actions, s_task ? 0 : count, false);
    if (r < 0) return;
    const char* hit = actions[r];
    if (hit == cont) run_action(CONFLICT_CONTINUE, nullptr);
    else if (hit == abort_l) abort_open();
    else conflicts_show();
}

// ---- view ---------------------------------------------------------------------------------------------------------

static const char* use_label(u8 kind, bool ours, char* buf, u32 cap) {
    const char* name = ours ? s_names.ours : s_names.theirs;
    const bool deleted = (ours && kind == GCK_DELETED_BY_US) || (!ours && kind == GCK_DELETED_BY_THEM) || kind == GCK_BOTH_DELETED;
    if (deleted) snprintf(buf, cap, "Delete the file (as in %s)", name);
    else if (is_delete_kind(kind)) snprintf(buf, cap, "Use the modified file from %s", name);
    else snprintf(buf, cap, "Use the version from %s", name);
    return buf;
}

static void file_row(const RepoSnap* s, const GitStatusEntry& e, u32 row, f32 w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* path = git_status_str(&s->status, e.path);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    // One line per file: badge, path, status, then "Open in editor" and "Resolve" at the right.
    const f32 h = theme_header_height(), pad = theme_section_pad(), bs = ui_px(12);
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), ui_col(g_pal.card));
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ui_col(theme_mix(g_pal.card, g_pal.outline_variant, 0.6f)));
    ui_status_badge(dl, ImVec2(a.x + pad, floorf(a.y + (h - bs) * 0.5f)), bs, BADGE_CONFLICTED);
    const f32 tx = a.x + pad + bs + ui_px(6), lh = ImGui::GetTextLineHeight();
    const u32 marks = is_delete_kind(e.conflict) ? 0 : markers_of(path);
    char status[96];
    ImU32 scol = ui_col(g_pal.warn);
    if (is_delete_kind(e.conflict)) {
        snprintf(status, sizeof(status), "%s: choose a version", git_conflict_kind_name(e.conflict));
    } else if (marks == ~0u) {
        snprintf(status, sizeof(status), "%s", git_conflict_kind_name(e.conflict));
        scol = ui_col(g_pal.on_surface_variant);
    } else if (marks) {
        snprintf(status, sizeof(status), "%s: %u conflict%s", git_conflict_kind_name(e.conflict), marks, marks == 1 ? "" : "s");
    } else {
        snprintf(status, sizeof(status), "No conflicts remaining");
        scol = ui_col(g_pal.ok);
    }
    // Buttons at the right: Open in editor, Resolve (menu).
    ImGui::PushID((int)row);
    const f32 fh = ImGui::GetFrameHeight(), by = floorf(a.y + (h - fh) * 0.5f);
    const f32 rw = chg_button_w("Resolve      "), ew = chg_tool_button_w("Open in editor");
    const f32 bx = a.x + w - pad - rw;
    const bool deleted_here = e.conflict == GCK_DELETED_BY_US || e.conflict == GCK_BOTH_DELETED;
    ImGui::SetCursorScreenPos(ImVec2(bx - ui_px(4) - ew, by));
    if (deleted_here) ImGui::BeginDisabled();
    if (theme_tool_button("Open in editor")) {
        char full[2400];
        snprintf(full, sizeof(full), "%s\\%s", s_repo, path);
        for (char* p = full; *p; ++p)
            if (*p == '/') *p = '\\';
        app_open_in_editor(full);
    }
    if (deleted_here) ImGui::EndDisabled();
    ImGui::SetCursorScreenPos(ImVec2(bx, by));
    if (s_task) ImGui::BeginDisabled();
    if (theme_button("Resolve      ")) ImGui::OpenPopup("##use");
    const ImVec2 rmax = ImGui::GetItemRectMax();
    ui_icon(dl, ICON_CHEVRON_DOWN, ImVec2(floorf(rmax.x - ui_px(12)), floorf(by + fh * 0.5f)), ui_px(9), ui_col(g_pal.on_surface_variant));
    if (s_task) ImGui::EndDisabled();
    if (ImGui::BeginPopup("##use")) {
        char label[400];
        if (ImGui::MenuItem(use_label(e.conflict, true, label, sizeof(label)))) run_action(CONFLICT_TAKE_OURS, path);
        if (ImGui::MenuItem(use_label(e.conflict, false, label, sizeof(label)))) run_action(CONFLICT_TAKE_THEIRS, path);
        ImGui::Separator();
        if (ImGui::MenuItem("Mark as resolved", nullptr, false, marks == 0 || is_delete_kind(e.conflict))) run_action(CONFLICT_MARK_RESOLVED, path);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && marks && marks != ~0u && !is_delete_kind(e.conflict))
            theme_tooltip("The file still has conflict markers.");
        ImGui::EndPopup();
    }
    ImGui::PopID();
    // Path first (cut from the left), the status after it in what is left (at least ~40 %).
    const f32 tw = bx - ui_px(12) - ew - tx, ty = floorf(a.y + (h - lh) * 0.5f);
    const f32 status_w = fminf(ImGui::CalcTextSize(status).x, tw * 0.45f);
    const f32 pw = ui_path_text(dl, ImVec2(tx, ty), tw - status_w - ui_px(12), path, ui_col(g_pal.on_surface_variant), ui_col(g_pal.on_surface));
    ui_text_ellipsis(dl, ImVec2(tx + pw + ui_px(12), ty), tw - pw - ui_px(12), status, scol);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(w, 0.0f));
}

void conflicts_content() {
    const RepoSnap* s = repo_snap();
    if (!s) return;
    sync(s);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    const f32 pad = theme_section_pad(), w = fmaxf(avail.x - pad * 2.0f, ui_px(60));
    const f32 x = a.x + pad;
    char title[400];
    op_title(s, title, sizeof(title));
    const u32 n = s->status.conflicted;

    // Footer first (fixed at the bottom): abort / skip / continue.
    const f32 fh = ImGui::GetFrameHeight(), foot_h = op_active(s) ? fh + ui_px(12) : 0.0f;
    const bool merge = s->state.op == GIT_OP_MERGE;
    const f32 lh = ImGui::GetTextLineHeight();
    const f32 msg_h = merge ? floorf(lh * 4.0f + ImGui::GetStyle().FramePadding.y * 2.0f + ui_px(10)) : 0.0f;

    // Two header lines: "Resolve conflicts · <operation>", then what to do.
    ImDrawList* hdl = ImGui::GetWindowDrawList();
    const f32 ty = a.y + ui_px(6);
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const char* head = n ? "Resolve conflicts" : "Conflicts resolved";
    hdl->AddText(ImVec2(x, ty), ui_col(g_pal.on_surface), head);
    const f32 hw = ImGui::CalcTextSize(head).x;
    ImGui::PopFont();
    char op_line[440];
    snprintf(op_line, sizeof(op_line), "\xC2\xB7  %s", title);
    ui_text_ellipsis(hdl, ImVec2(x + hw + ui_px(6), ty), w - hw - ui_px(6), op_line, ui_col(g_pal.on_surface_variant));
    char sub[200];
    if (n) snprintf(sub, sizeof(sub), "%u conflicted file%s. Choose a version or edit the file, then continue.", n, n == 1 ? "" : "s");
    else if (op_active(s)) snprintf(sub, sizeof(sub), "Every conflict is resolved: continue to finish the %s.", conflict_op_verb(s->state.op));
    else snprintf(sub, sizeof(sub), "Every conflict is resolved. The stash is kept until you discard it.");
    ui_text_ellipsis(hdl, ImVec2(x, ty + lh + ui_px(2)), w, sub, ui_col(g_pal.on_surface_variant));
    const f32 list_y = floorf(ty + lh * 2.0f + ui_px(8));
    // The list is as tall as its rows (scrolling only when they don't fit); message and buttons follow right below.
    u32 unmerged = 0;
    for (u32 i = 0; i < s->status.entries.count; ++i) unmerged += s->status.entries.data[i].kind == GSK_UNMERGED;
    const f32 rows_h = theme_header_height() * (f32)(unmerged ? unmerged : 1) + 2.0f;
    const f32 list_h = fminf(rows_h, fmaxf(a.y + avail.y - list_y - foot_h - msg_h - ui_px(6), ui_px(40)));

    // Conflicted files.
    ImGui::SetCursorScreenPos(ImVec2(x, list_y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_pal.card);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##conflicts", ImVec2(w, list_h), ImGuiChildFlags_Borders);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));   // rows back to back
    const f32 cw = ImGui::GetContentRegionAvail().x;
    u32 row = 0;
    for (u32 i = 0; i < s->status.entries.count; ++i) {
        const GitStatusEntry& e = s->status.entries.data[i];
        if (e.kind == GSK_UNMERGED) file_row(s, e, row++, cw);
    }
    if (!row) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + ui_px(8), p.y + ui_px(6)), ui_col(g_pal.ok), "No conflicted files left.");
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // Merge commit message (label + 3 lines).
    f32 y = list_y + list_h + ui_px(6);
    if (merge) {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::TextColored(g_pal.on_surface_variant, "Merge commit message");
        ImGui::SetCursorScreenPos(ImVec2(x, ImGui::GetItemRectMax().y + ui_px(2)));
        ImGui::InputTextMultiline("##merge_msg", s_msg, sizeof(s_msg), ImVec2(w, floorf(lh * 3.0f + ImGui::GetStyle().FramePadding.y * 2.0f)),
                              ImGuiInputTextFlags_WordWrap);
        y = ImGui::GetItemRectMax().y + ui_px(6);
    }

    // Footer: Abort (left), Skip + Continue (right).
    if (op_active(s)) {
        const char* verb = conflict_op_verb(s->state.op);
        char abort_l[64], cont[64];
        snprintf(abort_l, sizeof(abort_l), "Abort %s", verb);
        snprintf(cont, sizeof(cont), "Continue %s", verb);
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        const bool busy = s_task != 0;     // Skip / Continue start a task: End must match Begin
        if (busy) ImGui::BeginDisabled();
        if (theme_button(abort_l)) abort_open();
        const f32 cw2 = chg_button_w(cont);
        f32 rx = x + w - cw2;
        const bool ok = can_continue(s) && !s_task && (!merge || s_msg[0]);
        if (!merge) {
            const bool am = s->state.op == GIT_OP_AM;
            const char* skip = am ? "Skip this patch" : "Skip this commit";
            const f32 sw = chg_button_w(skip);
            ImGui::SetCursorScreenPos(ImVec2(rx - ui_px(6) - sw, y));
            if (theme_button(skip)) run_action(CONFLICT_SKIP, nullptr);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                theme_tooltip(am ? "Leave this patch out and go on with the next one" : "Leave this commit out and go on with the next one");
        }
        ImGui::SetCursorScreenPos(ImVec2(rx, y));
        if (!ok) ImGui::BeginDisabled();
        if (theme_button_primary(cont)) run_action(CONFLICT_CONTINUE, nullptr);
        if (!ok) ImGui::EndDisabled();
        if (busy) ImGui::EndDisabled();
        if (!ok && !s_task && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            theme_tooltip(merge && !s_msg[0] ? "Enter a commit message." : "Resolve every conflicted file first.");
    }
    (void)dl;
}

void conflicts_abort_ask() {
    const RepoSnap* s = repo_snap();
    if (s && op_active(s)) abort_open();
}

// The abort confirmation lives here but is drawn from the Changes dialogs.
void conflicts_dialogs_draw() {
    ui_repo_keep(&s_abort_repo, &s_confirm_abort);
    const RepoSnap* s = repo_snap();
    char title[96];
    const char* verb = s ? conflict_op_verb(s->state.op) : "";
    snprintf(title, sizeof(title), "Abort the %s?", verb);
    if (ui_modal_begin("##abort", title, &s_confirm_abort, ui_px(400))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::Text("Aborting puts the branch back to where it was before the %s. Resolved conflicts and changes made during it are lost.", verb);
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel", "Abort" };
        if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) run_action(CONFLICT_ABORT, nullptr);
        ui_modal_end();
    }
}
