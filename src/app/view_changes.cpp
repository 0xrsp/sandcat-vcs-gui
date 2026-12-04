// Changes tab: the changed files with per-file / per-line selection (changes_logic.h keeps it by path across
// refreshes), the selected file's diff with line selection, file / line context menus, the Changes banners.
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/diff_view.h"
#include "app/file_list.h"
#include "app/hotkeys.h"
#include "app/image_view.h"
#include "app/settings.h"
#include "app/views.h"
#include "app/widgets.h"
#include "imgui.h"
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ChgSet s_set;
static char s_set_repo[1024];           // repository the store belongs to
static u32 s_set_gen;                   // snapshot generation it was synced with (0 = none)
static FileListState s_list = { -1, false, false, -1, -1 };
static char s_sel_path[1024];           // selected path, kept across refreshes
static bool s_picked;                   // the user picked a file (overrides the conflicts view for non-conflicted files)
static DiffViewState s_dv;

// The displayed diff: line-selectable diffs live in the store (s_set.files[i].diff); with "hide whitespace" a separate
// read-only -w diff is shown instead.
static u32 s_seq;                       // load request counter (results of older requests are dropped)
namespace {
struct ChgDisplayLoad {
    u32 seq;                            // the latest request for the displayed file
    char path[1024];
    u32 gen;
    bool ws;
    bool busy;
};
}  // namespace
static ChgDisplayLoad s_disp;
static DiffFile* s_ws_diff;             // -w diff of s_ws_path at s_ws_gen
static char s_ws_path[1024];
static u32 s_ws_gen;

ChgSet* changes_set() { return repo_snap() ? &s_set : nullptr; }
i32 changes_selected() { return s_list.selected >= 0 && (u32)s_list.selected < s_set.files.count ? s_list.selected : -1; }
bool changes_file_picked() { return s_picked; }
void changes_file_picked_clear() { s_picked = false; }

static void free_ws_diff() {
    if (s_ws_diff) {
        diff_file_free(s_ws_diff);
        free(s_ws_diff);
        s_ws_diff = nullptr;
    }
    s_ws_path[0] = 0;
}

// ---- diff loading ---------------------------------------------------------------------------------------------

namespace {
struct ChgDiffReq {
    u32 seq, gen;
    bool ws, untracked, unlimited, display;
    char repo[1024];
    char path[1024];
    char old_path[1024];
};
}  // namespace

static void diff_work(TaskCtx* t) {
    ChgDiffReq* r = (ChgDiffReq*)t->user;
    DiffFile* f = (DiffFile*)calloc(1, sizeof(DiffFile));
    if (!f) return;
    t->payload = f;
    DiffOpts o = {};
    o.ignore_whitespace = r->ws;
    o.context = -1;
    o.max_bytes = r->unlimited ? 0 : 5 * MiB;
    o.max_lines = r->unlimited ? 0 : 200000;
    t->ok = r->untracked ? git_diff_untracked(r->repo, r->path, &o, f, &t->err)
                         : git_diff_worktree(r->repo, r->path, r->old_path[0] ? r->old_path : nullptr, &o, f, &t->err);
}

static void diff_done(TaskCtx* t) {
    ChgDiffReq* r = (ChgDiffReq*)t->user;
    DiffFile* f = (DiffFile*)t->payload;
    const bool current = !strcmp(r->repo, s_set_repo);
    if (r->display && r->seq == s_disp.seq) s_disp.busy = false;
    if (current && t->ok && f) {
        if (r->ws) {
            if (r->seq == s_disp.seq) {
                free_ws_diff();
                s_ws_diff = f;
                f = nullptr;
                snprintf(s_ws_path, sizeof(s_ws_path), "%s", r->path);
                s_ws_gen = r->gen;
            }
        } else {
            const i32 i = chg_find(&s_set, r->path);
            if (i >= 0 && r->seq > s_set.files.data[i].seq) {
                chg_adopt_diff(&s_set, (u32)i, f);
                f = nullptr;
                s_set.files.data[i].seq = r->seq;
                s_set.files.data[i].gen = r->gen;
            }
        }
    }
    if (f) {
        diff_file_free(f);
        free(f);
    }
    free(r);
}

static void load_diff(u32 i, bool ws, bool display) {
    const ChgFile& cf = s_set.files.data[i];
    ChgDiffReq* r = (ChgDiffReq*)calloc(1, sizeof(ChgDiffReq));
    if (!r) return;
    r->seq = ++s_seq;
    r->gen = s_set_gen;
    r->ws = ws;
    r->display = display;
    r->untracked = cf.status == DFS_UNTRACKED;
    r->unlimited = cf.unlimited;
    snprintf(r->repo, sizeof(r->repo), "%s", s_set_repo);
    snprintf(r->path, sizeof(r->path), "%s", chg_str(&s_set, cf.path));
    if (cf.old_path) snprintf(r->old_path, sizeof(r->old_path), "%s", chg_str(&s_set, cf.old_path));
    const TaskDesc d = { "Loading diff", s_set_repo, TASK_READ, diff_work, diff_done, r };
    if (!task_start(&d)) {
        free(r);
        return;
    }
    if (display) {
        s_disp.seq = r->seq;
        snprintf(s_disp.path, sizeof(s_disp.path), "%s", r->path);
        s_disp.gen = r->gen;
        s_disp.ws = ws;
        s_disp.busy = true;
    }
}

// Starts the displayed file's diff when it isn't current (and isn't loading already).
static void ensure_display() {
    const i32 i = changes_selected();
    if (i < 0 || s_set.files.data[i].conflicted) return;
    const ChgFile& f = s_set.files.data[i];
    const char* path = chg_str(&s_set, f.path);
    const bool ws = g_settings.diff_hide_whitespace;
    if (s_disp.busy && s_disp.ws == ws && s_disp.gen == s_set_gen && !strcmp(s_disp.path, path)) return;
    const bool have = ws ? s_ws_diff && s_ws_gen == s_set_gen && !strcmp(s_ws_path, path) : f.diff && f.gen == s_set_gen;
    if (!have) load_diff((u32)i, ws, true);
}

void changes_reload_partial() {
    for (u32 i = 0; i < s_set.files.count; ++i)
        if (s_set.files.data[i].state == DSS_PARTIAL) load_diff(i, false, (i32)i == changes_selected());
}

// ---- store <-> snapshot ---------------------------------------------------------------------------------------

static void reset_store(const char* repo) {
    chg_free(&s_set);
    free_ws_diff();
    diff_view_reset(&s_dv);
    snprintf(s_set_repo, sizeof(s_set_repo), "%s", repo ? repo : "");
    s_set_gen = 0;
    s_list = { -1, false, false, -1, -1 };
    s_sel_path[0] = 0;
    s_disp = {};
    s_picked = false;
    stash_view_set(false);
}

static void select_row(i32 i) {
    s_list.selected = i;
    s_list.scroll_to_selected = true;
    if (i >= 0) {
        snprintf(s_sel_path, sizeof(s_sel_path), "%s", chg_path(&s_set, (u32)i));
        if (!chg_marked_count(&s_set)) s_set.files.data[i].marked = true;
    } else {
        s_sel_path[0] = 0;
    }
}

void changes_sync() {
    const RepoSnap* s = repo_snap();
    const char* rp = repo_path();
    if (!s || !rp) {
        if (s_set_repo[0]) reset_store(nullptr);
        return;
    }
    if (strcmp(rp, s_set_repo) != 0) reset_store(rp);
    if (s->gen == s_set_gen) return;
    static bool had_conflicts;
    s_set_gen = s->gen;
    chg_sync(&s_set, &s->status);
    if (!had_conflicts && s->status.conflicted) s_picked = false;     // conflicts appeared: show them
    had_conflicts = s->status.conflicted != 0;
    i32 sel = chg_find(&s_set, s_sel_path);
    if (sel < 0 && s_set.files.count) {
        sel = s_list.selected >= 0 ? s_list.selected : 0;
        if (sel >= (i32)s_set.files.count) sel = (i32)s_set.files.count - 1;
    }
    if (sel < 0 || strcmp(s_sel_path, chg_path(&s_set, (u32)sel)) != 0) {     // another file: marks + view start over
        for (u32 i = 0; i < s_set.files.count; ++i) s_set.files.data[i].marked = false;
        diff_view_reset(&s_dv);
    }
    s_list.selected = sel;
    if (sel >= 0) {
        snprintf(s_sel_path, sizeof(s_sel_path), "%s", chg_path(&s_set, (u32)sel));
        if (!chg_marked_count(&s_set)) s_set.files.data[sel].marked = true;
    }
    // Partially selected files are re-diffed so their selection follows the file; other diffs are dropped (they
    // are loaded again when shown) so memory stays at the displayed + partial ones.
    for (u32 i = 0; i < s_set.files.count; ++i) {
        ChgFile& f = s_set.files.data[i];
        if ((i32)i == sel) continue;
        if (f.state == DSS_PARTIAL) load_diff(i, false, false);
        else if (f.diff) chg_drop_diff(&s_set, i);
    }
    ensure_display();
}

void changes_after_commit() {
    chg_set_all(&s_set, true);
    for (u32 i = 0; i < s_set.files.count; ++i) s_set.files.data[i].gen = 0;
}

void changes_select_path(const char* path) {
    const i32 i = chg_find(&s_set, path);
    if (i < 0) return;
    for (u32 k = 0; k < s_set.files.count; ++k) s_set.files.data[k].marked = false;
    select_row(i);
    s_picked = !s_set.files.data[i].conflicted;
    stash_view_set(false);
    ensure_display();
}

static void mark(void*, u8 op, u32 first, u32 last);

// Dev hook for scripted screenshots (they ignore real input): LWGH_DEV_CHANGES="select=<path>;partial;multi;
// coauthors;summary=<text>;image=<2up|swipe|onion>;commit;dialog=<discard|identity|stash|overwrite|abort|discard-lines|recycle-refused>". Applied once, after the
// first snapshot (partial / discard-lines: when the selected file's diff is loaded).
static void dev_hook() {
    static char spec[1024];
    static int state;           // 0 = not read, 1 = waiting, 2 = done
    if (state == 2) return;
    if (state == 0) {
        state = GetEnvironmentVariableA("LWGH_DEV_CHANGES", spec, sizeof(spec)) ? 1 : 2;
        if (state == 2) return;
    }
    if (!repo_snap()) return;
    auto opt = [](const char* key, char* val, u32 cap) {
        const size_t kl = strlen(key);
        for (const char* p = spec; *p;) {
            const char* e = strchr(p, ';');
            if (!e) e = p + strlen(p);
            if (!strncmp(p, key, kl) && (p + kl == e || p[kl] == '=')) {
                if (val) snprintf(val, cap, "%.*s", p + kl == e ? 0 : (int)(e - p - kl - 1), p + kl + 1);
                return true;
            }
            p = *e ? e + 1 : e;
        }
        return false;
    };
    char v[512];
    if (opt("select", v, sizeof(v))) changes_select_path(v);
    const i32 i = changes_selected();
    const bool need_diff = opt("partial", nullptr, 0) || (opt("dialog", v, sizeof(v)) && !strcmp(v, "discard-lines"));
    if (need_diff && (i < 0 || !s_set.files.data[i].diff)) return;      // wait for the diff
    if (opt("partial", nullptr, 0) && i >= 0) {
        const DiffFile* d = s_set.files.data[i].diff;
        if (d->hunks.count > 1) chg_toggle_hunk(&s_set, (u32)i, 0);
        for (u32 l = 0, n = 0; l < d->lines.count && n < 2; ++l)
            if (d->lines.data[l].kind == DL_ADD) { chg_set_line(&s_set, (u32)i, l, false); ++n; }
    }
    if (opt("multi", nullptr, 0) && s_set.files.count) mark(nullptr, FLM_ONLY, 0, s_set.files.count > 3 ? 2 : s_set.files.count - 1);
    commit_box_dev(opt("coauthors", nullptr, 0), opt("summary", v, sizeof(v)) ? v : nullptr);
    if (opt("image", v, sizeof(v))) image_diff_set_mode(!strcmp(v, "swipe") ? 1 : !strcmp(v, "onion") ? 2 : 0);
    if (opt("dialog", v, sizeof(v))) {
        if (!strcmp(v, "discard") && i >= 0) discard_files_ask((const u32*)&i, 1);
        if (!strcmp(v, "recycle-refused") && i >= 0) discard_refused_dev((u32)i);
        if (!strcmp(v, "discard-lines") && i >= 0) discard_lines_ask((u32)i, &s_set.files.data[i].sel, "the selected lines");
        if (!strcmp(v, "identity")) identity_prompt_open(true);
        if (!strcmp(v, "stash")) stash_view_set(true);
        if (!strcmp(v, "overwrite")) stash_all();
        if (!strcmp(v, "abort")) conflicts_abort_ask();
    }
    if (opt("commit", nullptr, 0)) cmd_commit();
    state = 2;
}

u32 changes_count() {
    const RepoSnap* s = repo_snap();
    return s ? s->status.entries.count : 0;
}

// ---- file list ------------------------------------------------------------------------------------------------

static void file_get(void*, u32 i, FileListItem* out) {
    const ChgFile& f = s_set.files.data[i];
    out->path = chg_str(&s_set, f.path);
    out->old_path = f.old_path ? chg_str(&s_set, f.old_path) : nullptr;
    out->badge = f.status;
    out->check = chg_check(&s_set, i);
}

static bool is_marked(void*, u32 i) { return i < s_set.files.count && s_set.files.data[i].marked; }

static void mark(void*, u8 op, u32 first, u32 last) {
    if (op == FLM_TOGGLE) {
        if (first < s_set.files.count) s_set.files.data[first].marked = !s_set.files.data[first].marked;
        return;
    }
    for (u32 i = 0; i < s_set.files.count; ++i) s_set.files.data[i].marked = i >= first && i <= last;
}

// The rows an action on row `row` applies to: every marked row when `row` is marked, else just `row`.
static u32 action_rows(u32 row, Vec<u32>* out) {
    out->count = 0;
    if (row < s_set.files.count && s_set.files.data[row].marked) {
        for (u32 i = 0; i < s_set.files.count; ++i)
            if (s_set.files.data[i].marked) vec_push(out, i);
    } else if (row < s_set.files.count) {
        vec_push(out, row);
    }
    return out->count;
}

static void full_path(const char* rel, char* out, u32 cap) {
    snprintf(out, cap, "%s\\%s", s_set_repo, rel);
    for (char* p = out; *p; ++p)
        if (*p == '/') *p = '\\';
}

static void file_menu(void*, u32 row) {
    Vec<u32> rows = {};
    const u32 n = action_rows(row, &rows);
    if (!n) return;
    const ChgFile& f = s_set.files.data[rows.data[0]];
    const char* path = chg_str(&s_set, f.path);
    char label[600];
    if (n == 1) snprintf(label, sizeof(label), "Discard changes...");
    else snprintf(label, sizeof(label), "Discard %u files...", n);
    if (ImGui::MenuItem(label)) discard_files_ask(rows.data, n);
    ImGui::Separator();
    if (n > 1 && !conflicts_resolving()) {
        u32 on = 0, off = 0;
        for (u32 i = 0; i < n; ++i) {
            on += s_set.files.data[rows.data[i]].state == DSS_ALL;
            off += s_set.files.data[rows.data[i]].state == DSS_NONE;
        }
        if (ImGui::MenuItem("Include in commit", nullptr, false, on < n))
            for (u32 i = 0; i < n; ++i) chg_set_included(&s_set, rows.data[i], true);
        if (ImGui::MenuItem("Exclude from commit", nullptr, false, off < n))
            for (u32 i = 0; i < n; ++i) chg_set_included(&s_set, rows.data[i], false);
        ImGui::Separator();
    }
    {
        Vec<const char*> paths = {};
        for (u32 i = 0; i < n; ++i) vec_push(&paths, chg_path(&s_set, rows.data[i]));
        if (n == 1) snprintf(label, sizeof(label), "Ignore file (add to .gitignore)");
        else snprintf(label, sizeof(label), "Ignore %u files (add to .gitignore)", n);
        if (ImGui::MenuItem(label)) ignore_files(paths.data, paths.count, false);
        char pat[300];
        if (n == 1 && chg_ignore_pattern(path, true, pat, sizeof(pat))) {
            char esc[400];
            snprintf(label, sizeof(label), "Ignore all %s files (add to .gitignore)", ui_label_esc(pat, esc, sizeof(esc)));
            if (ImGui::MenuItem(label)) ignore_files(paths.data, 1, true);
        }
        vec_free(&paths);
    }
    if (n == 1) {
        ImGui::Separator();
        char full[2400];
        full_path(path, full, sizeof(full));
        if (ImGui::MenuItem("Copy file path")) ImGui::SetClipboardText(full);
        if (ImGui::MenuItem("Copy relative file path")) ImGui::SetClipboardText(path);
        ImGui::Separator();
        const bool exists = f.status != DFS_DELETED;
        if (ImGui::MenuItem("Show in Explorer", nullptr, false, exists)) app_show_in_explorer(full);
        if (ImGui::MenuItem("Open in external editor", nullptr, false, exists)) app_open_in_editor(full);
        if (ImGui::MenuItem("Open with default program", nullptr, false, exists)) open_default_program(full);
    }
    vec_free(&rows);
}

void changes_sidebar() {
    changes_sync();
    dev_hook();
    const RepoSnap* s = repo_snap();
    const u32 n = s ? s_set.files.count : 0;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const f32 stash_h = s ? stash_entry_height() : 0.0f;
    const bool checks = !conflicts_resolving();     // the conflicts view's Continue commits: nothing to include
    FileListDesc d = { n, file_get, file_menu, nullptr, checks, checks, chg_header_check(&s_set), s ? "No local changes" : "Loading...",
                       is_marked, mark };
    const FileListResult r = file_list_draw("##changes", &d, &s_list, ImVec2(avail.x, fmaxf(avail.y - stash_h, 1.0f)));
    if (stash_h > 0.0f) stash_entry(avail.x);
    if (!s) return;
    if (r.header_toggled && checks) chg_set_all(&s_set, chg_header_check(&s_set) != 1);
    if (checks && r.toggled >= 0 && (u32)r.toggled < n) {
        const ChgFile& t = s_set.files.data[r.toggled];
        if (t.marked && chg_marked_count(&s_set) > 1) {
            const bool on = t.state != DSS_ALL;
            for (u32 i = 0; i < n; ++i)
                if (s_set.files.data[i].marked) chg_set_included(&s_set, i, on);
        } else {
            chg_toggle(&s_set, (u32)r.toggled);
        }
    }
    if (r.selection_changed && s_list.selected >= 0) {
        snprintf(s_sel_path, sizeof(s_sel_path), "%s", chg_path(&s_set, (u32)s_list.selected));
        s_picked = !s_set.files.data[s_list.selected].conflicted;
        stash_view_set(false);
        diff_view_reset(&s_dv);
        ensure_display();
    }
    if (r.activated >= 0 && (u32)r.activated < n && s_set.files.data[r.activated].status != DFS_DELETED) {
        char full[2400];
        full_path(chg_path(&s_set, (u32)r.activated), full, sizeof(full));
        app_open_in_editor(full);
    }
}

// ---- diff content ---------------------------------------------------------------------------------------------

static u32 sel_index(void* user) { return (u32)(uintptr_t)user; }
static bool sel_is(void* user, u32 line) {
    const u32 i = sel_index(user);
    return i < s_set.files.count && diff_sel_get(&s_set.files.data[i].sel, line);
}
static void sel_set(void* user, u32 line, bool on) { chg_set_line(&s_set, sel_index(user), line, on); }
static void sel_hunk(void* user, u32 hunk) { chg_toggle_hunk(&s_set, sel_index(user), hunk); }

static void show_anyway(void* user) {
    const u32 i = sel_index(user);
    if (i >= s_set.files.count) return;
    s_set.files.data[i].unlimited = true;
    s_set.files.data[i].gen = 0;
    s_ws_gen = 0;
    ensure_display();
}

static u32 hunk_of(const DiffFile* f, u32 line) {
    for (u32 h = 0; h < f->hunks.count; ++h)
        if (line >= f->hunks.data[h].first_line && line < f->hunks.data[h].first_line + f->hunks.data[h].line_count) return h;
    return DIFF_VIEW_NONE;
}

static void diff_menu(void* user, u32 line) {
    const u32 i = sel_index(user);
    if (i >= s_set.files.count) return;
    ChgFile& f = s_set.files.data[i];
    if (g_settings.diff_hide_whitespace || !f.diff || f.diff != s_dv.key_file) {
        ImGui::MenuItem("Show whitespace changes to discard lines", nullptr, false, false);
        return;
    }
    const DiffFile* d = f.diff;
    DiffSelection tmp = {};
    const bool change = line < d->lines.count && (d->lines.data[line].kind == DL_ADD || d->lines.data[line].kind == DL_DEL);
    if (ImGui::MenuItem(line < d->lines.count && d->lines.data[line].kind == DL_ADD ? "Discard added line..." : "Discard removed line...",
                        nullptr, false, change)) {
        diff_sel_init(&tmp, d, false);
        diff_sel_set(&tmp, d, line, true);
        discard_lines_ask(i, &tmp, "this line");
    }
    const u32 h = line < d->lines.count ? hunk_of(d, line) : DIFF_VIEW_NONE;
    if (ImGui::MenuItem("Discard hunk...", nullptr, false, h != DIFF_VIEW_NONE)) {
        diff_sel_init(&tmp, d, false);
        diff_sel_toggle_hunk(&tmp, d, h);
        discard_lines_ask(i, &tmp, "this hunk");
    }
    char label[96];
    const u32 picked = diff_sel_count(&f.sel, d);
    snprintf(label, sizeof(label), "Discard selected lines (%u)...", picked);
    if (ImGui::MenuItem(label, nullptr, false, picked > 0 && f.state == DSS_PARTIAL)) discard_lines_ask(i, &f.sel, "the selected lines");
    diff_sel_free(&tmp);
}

// "N files selected" (multi-selection): bulk actions instead of a diff.
static void multi_content(u32 marked) {
    Vec<u32> rows = {};
    for (u32 i = 0; i < s_set.files.count; ++i)
        if (s_set.files.data[i].marked) vec_push(&rows, i);
    char title[64], discard[64];
    snprintf(title, sizeof(title), "%u files selected", marked);
    snprintf(discard, sizeof(discard), "Discard changes to %u files...", marked);
    const UiEmptyAction actions[] = {
        { "Include them in the commit", nullptr, nullptr, ICON_CHECK },
        { "Exclude them from the commit", nullptr, nullptr, ICON_X },
        { discard, "Untracked files go to the Recycle Bin", nullptr, ICON_WARN },
    };
    if (conflicts_resolving()) {        // no commit selection while resolving: only discarding
        if (ui_empty_state(ICON_FILE, title, "Ctrl+click or Shift+click files to change the selection.", actions + 2, 1) == 0)
            discard_files_ask(rows.data, rows.count);
        vec_free(&rows);
        return;
    }
    switch (ui_empty_state(ICON_FILE, title, "Ctrl+click or Shift+click files to change the selection.", actions, 3)) {
        case 0: for (u32 k = 0; k < rows.count; ++k) chg_set_included(&s_set, rows.data[k], true); break;
        case 1: for (u32 k = 0; k < rows.count; ++k) chg_set_included(&s_set, rows.data[k], false); break;
        case 2: discard_files_ask(rows.data, rows.count); break;
        default: break;
    }
    vec_free(&rows);
}

// A thin note strip above the diff.
static void note_strip(const char* text, const char* button, bool* pressed) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, h = floorf(ImGui::GetFrameHeight() + ui_px(8));
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, g_pal.warn, 0.10f));
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(ImGuiCol_Border));
    ui_icon(dl, ICON_INFO, ImVec2(floorf(a.x + ui_px(20)), floorf(a.y + h * 0.5f)), ui_px(14), ui_col(g_pal.warn));
    f32 bw = 0.0f;
    if (button) {
        bw = chg_tool_button_w(button);
        ImGui::SetCursorScreenPos(ImVec2(a.x + w - bw - ui_px(10), floorf(a.y + (h - ImGui::GetFrameHeight()) * 0.5f)));
        if (theme_tool_button(button) && pressed) *pressed = true;
    }
    ui_text_ellipsis(dl, ImVec2(a.x + ui_px(34), floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), w - ui_px(44) - bw, text,
                     ui_col(g_pal.on_surface));
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(w, 0.0f));
}

void changes_content() {
    changes_sync();
    if (stash_view_active()) {
        stash_content();
        return;
    }
    const RepoSnap* s = repo_snap();
    if (!s || !s_set.files.count) {
        char k0[32], k1[32], k2[32];
        const UiEmptyAction actions[] = {
            { "Open the repository in your editor", nullptr, cmd_keys(CMD_OPEN_EDITOR, k0, sizeof(k0)), ICON_FILE },
            { "View the files in Explorer", nullptr, cmd_keys(CMD_SHOW_IN_EXPLORER, k1, sizeof(k1)), ICON_FOLDER },
            { "Open a terminal here", nullptr, cmd_keys(CMD_OPEN_SHELL, k2, sizeof(k2)), ICON_CHEVRON_RIGHT },
        };
        const char* title = s ? "No local changes" : "Loading...";
        switch (ui_empty_state(ICON_CHECK, title, s ? "There are no uncommitted changes in this repository." : nullptr, actions, s ? 3 : 0)) {
            case 0: cmd_open_editor(); break;
            case 1: cmd_show_in_explorer(); break;
            case 2: cmd_open_shell(); break;
            default: break;
        }
        return;
    }
    const u32 marked = chg_marked_count(&s_set);
    if (marked > 1) {
        multi_content(marked);
        return;
    }
    const i32 i = changes_selected();
    if (i < 0) {
        ui_empty_state(ICON_FILE, "No file selected", nullptr, nullptr, 0);
        return;
    }
    ensure_display();
    ChgFile& f = s_set.files.data[i];
    const char* path = chg_str(&s_set, f.path);
    const bool ws = g_settings.diff_hide_whitespace;
    const DiffFile* d = ws ? (s_ws_diff && !strcmp(s_ws_path, path) ? s_ws_diff : nullptr) : f.diff;
    diff_view_header(path, f.old_path ? chg_str(&s_set, f.old_path) : nullptr, f.status, d ? d->added : 0, d ? d->removed : 0);
    if (f.conflicted) {
        bool go = false;
        note_strip("This file has conflicts.", "Resolve conflicts", &go);
        if (go) conflicts_show();
        ui_empty_state(ICON_WARN, "Conflicted file", "Choose a version or edit the file in the conflicts view.", nullptr, 0);
        return;
    }
    if (ws && d && d->lines.count) {
        bool show = false;
        note_strip("Whitespace changes are hidden: lines can't be selected or discarded here.", "Show whitespace", &show);
        if (show) {
            g_settings.diff_hide_whitespace = false;
            settings_dirty();
        }
    }
    if (!d) {
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(a.x + ui_px(16), a.y + ui_px(16)), ui_col(g_pal.on_surface_variant),
                                            s_disp.busy ? "Loading the diff..." : "The diff couldn't be loaded.");
        return;
    }
    DiffViewOpts o = {};
    o.file = d;
    o.split = g_settings.diff_split;
    o.selectable = !ws;
    o.sel = { sel_is, sel_set, sel_hunk, (void*)(uintptr_t)i };
    o.show_anyway = show_anyway;
    o.user = (void*)(uintptr_t)i;
    o.context_menu = diff_menu;
    // Images: HEAD's version (the old name of a rename) vs the working-tree file; reloaded with every snapshot.
    const ImageDiffSrc img = { s_set_repo, s->status.initial ? nullptr : "HEAD", f.old_path ? chg_str(&s_set, f.old_path) : nullptr,
                               nullptr, path, s_set_gen };
    o.image = &img;
    diff_view_draw("##changes_diff", &o, &s_dv, ImGui::GetContentRegionAvail());
}

// ---- banners ----------------------------------------------------------------------------------------------------

void changes_banners() {
    const RepoSnap* s = repo_snap();
    if (!s || repo_state() != REPO_READY) return;
    changes_sync();
    char text[900];
    conflicts_banner();
    if (s->our_stash >= 0 && (u32)s->our_stash < s->stashes.entries.count && !stash_view_active()) {
        static char hidden_sha[72];
        const char* sha = git_stash_str(&s->stashes, s->stashes.entries.data[s->our_stash].sha);
        if (strcmp(hidden_sha, sha) != 0) {
            char ago[64];
            snprintf(text, sizeof(text), "You have stashed changes on this branch (%s).",
                     ui_time_ago(s->stashes.entries.data[s->our_stash].time, ago, sizeof(ago)));
            static const char* const actions[] = { "Restore", "View", "Discard" };
            const i32 r = ui_banner("##stash", BANNER_INFO, text, actions, 3, true);
            if (r == 0) stash_restore();
            if (r == 1) stash_view_set(true);
            if (r == 2) stash_discard_ask();
            if (r == BANNER_CLOSE) snprintf(hidden_sha, sizeof(hidden_sha), "%s", sha);
        }
    }
    // Shown while HEAD is the commit made here (a snapshot from before the commit may still be current: no forgetting
    // on a mismatch, the banner just waits).
    const char* last = commit_last_sha();
    if (last[0]) {
        const char* head = git_status_str(&s->status, s->status.branch_oid);
        if (!strcmp(head, last)) {
            const bool pushed = s->has_upstream && !git_str_list_contains(&s->unpushed, last);
            if (pushed) snprintf(text, sizeof(text), "Committed \"%s\". It has been pushed, so it can't be undone here.", commit_last_summary());
            else snprintf(text, sizeof(text), "Committed \"%s\".", commit_last_summary());
            static const char* const actions[] = { "Undo" };
            const i32 r = ui_banner("##undo", BANNER_SUCCESS, text, actions, pushed || commit_box_busy() ? 0 : 1, true);
            if (r == 0) undo_last_commit();
            if (r == BANNER_CLOSE) commit_forget_last();
        }
    }
    if (!s->identity.name[0] || !s->identity.email[0]) {
        static const char* const actions[] = { "Set name and email" };
        if (ui_banner("##identity", BANNER_WARN, "Git doesn't know your name and email yet: commits need them.", actions, 1, false) == 0)
            identity_prompt_open(false);
    }
    if (repo_error()[0]) {
        snprintf(text, sizeof(text), "Refreshing failed: %s", repo_error());
        static const char* const actions[] = { "Try again" };
        if (ui_banner("##refresh_err", BANNER_ERROR, text, actions, 1, false) == 0) repo_refresh();
    } else if (s->partial_error[0]) {
        snprintf(text, sizeof(text), "Some repository information could not be read: %s", s->partial_error);
        ui_banner("##partial", BANNER_WARN, text, nullptr, 0, false);
    }
}

void changes_dialogs() {
    changes_dialogs_draw();
    stash_dialogs_draw();
    conflicts_dialogs_draw();
}

void cmd_discard_all() {
    g_app.tab = TAB_CHANGES;
    discard_all_ask();
}

void cmd_stash_all() { stash_all(); }

void cmd_show_stash() {
    const RepoSnap* s = repo_snap();
    if (!s || s->our_stash < 0) return;
    g_app.tab = TAB_CHANGES;
    stash_view_set(!stash_view_active());
}
