// Worktree dialogs: new worktree (an existing free branch, or a new branch from a base; its folder; open it after),
// remove (confirmed; changes in it ask again before forcing), and the operations without a dialog (prune, lock,
// unlock). The git work is nav_wt_run (nav_logic.h) on write tasks.
#include "app/app.h"
#include "app/modal.h"
#include "app/nav_logic.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/widgets.h"
#include "zc/str.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
struct WtTask {
    NavWtReq req;
    GitOpResult res;
    bool open_after;            // add: open the new worktree when it is there
};
}  // namespace

// The repository each dialog was opened on (modal.h): another repository opened under it closes the dialog.
enum { WD_NEW, WD_REMOVE, WD_FORCE, WD_COUNT };
static UiRepoBind s_bind[WD_COUNT];
static bool s_new_open, s_new_running, s_remove_open, s_force_open;
static char s_rm_path[1024], s_rm_branch[256];

static const char* this_top() {
    const GitRepoInfo* info = repo_info();
    return info ? git_repo_str(info, info->toplevel) : "";
}

static const GitWt* wt_find(const RepoSnap* s, const char* path) {
    const i32 i = s ? git_wt_find(&s->worktrees, path) : -1;
    return i >= 0 ? &s->worktrees.items.data[i] : nullptr;
}

void worktree_open_path(const char* path) {
    if (path && path[0]) repo_select_path(path);
}

// ---- running ----------------------------------------------------------------------------------------------------------

static void wt_work(TaskCtx* t) {
    WtTask* w = (WtTask*)t->user;
    t->ok = nav_wt_run(&w->req, &w->res, &t->err);
}

// A removed worktree listed in the repository list would only show up there as missing.
static void unlist(const char* path) {
    for (u32 i = 0; i < g_settings.repo_count; ++i) {
        if (!git_wt_path_same(g_settings.repos[i].path, path)) continue;
        settings_remove_repo(i);
        toolbar_repo_meta_reload();
        return;
    }
}

static void wt_done(TaskCtx* t) {
    WtTask* w = (WtTask*)t->user;
    const NavWtReq& r = w->req;
    if (r.op == NAV_WT_ADD) s_new_running = false;
    if (t->ok) {
        if (r.op == NAV_WT_ADD) {
            s_new_open = false;
            if (w->open_after) worktree_open_path(r.path);
        } else if (r.op == NAV_WT_REMOVE) {
            unlist(r.path);
        }
    } else if (!task_was_cancelled(t)) {
        if (r.op == NAV_WT_REMOVE && !r.force && w->res.fail == GF_LOCAL_CHANGES) {
            snprintf(s_rm_path, sizeof(s_rm_path), "%s", r.path);
            ui_repo_bind_path(&s_bind[WD_FORCE], r.repo);
            s_force_open = true;
        } else {
            static const char* const titles[] = { "Creating the worktree failed", "Removing the worktree failed", "Pruning worktrees failed",
                                                  "Locking the worktree failed", "Unlocking the worktree failed" };
            ui_error_show(r.op < ARRAY_COUNT(titles) ? titles[r.op] : "The worktree operation failed", t->err.msg, nullptr);
        }
    }
    free(w);
}

static bool wt_start(const NavWtReq* r, bool open_after) {
    static const char* const labels[] = { "Creating the worktree", "Removing the worktree", "Pruning worktrees", "Locking the worktree",
                                          "Unlocking the worktree" };
    WtTask* w = (WtTask*)calloc(1, sizeof(WtTask));
    if (!w) return false;
    w->req = *r;
    w->open_after = open_after;
    snprintf(w->req.repo, sizeof(w->req.repo), "%s", repo_path() ? repo_path() : "");
    const TaskDesc d = { r->op < ARRAY_COUNT(labels) ? labels[r->op] : "Worktree", w->req.repo, TASK_WRITE, wt_work, wt_done, w };
    if (task_start(&d)) return true;
    free(w);
    return false;
}

void worktree_run(u8 op, const char* path) {
    NavWtReq r = {};
    r.op = op;
    snprintf(r.path, sizeof(r.path), "%s", path ? path : "");
    wt_start(&r, false);
}

// ---- new --------------------------------------------------------------------------------------------------------------

static int s_new_kind;                  // 0 an existing branch, 1 a new branch
static char s_new_branch[256];          // existing: the branch to check out
static char s_new_name[256];            // new: the name as typed
static char s_new_start[256];           // new: its base ("" = HEAD)
static char s_new_path[1024];
static char s_path_for[256];            // the branch the default folder was made for
static bool s_path_auto;                // the folder follows the branch (not typed / chosen)
static bool s_open_after = true;

// A local branch no worktree has checked out (git refuses the others).
static bool branch_free(const RepoSnap* s, const GitBranch& b) { return !b.remote_branch && !git_refs_str(&s->refs, b.worktree)[0]; }

// The main worktree's folder (new worktrees go next to it), else this one's.
static const char* main_top(const RepoSnap* s) {
    const GitWt* m = s->worktrees.items.count ? &s->worktrees.items.data[0] : nullptr;
    return m && m->is_main && !m->bare ? git_wt_str(&s->worktrees, m->path) : this_top();
}

void worktree_new_open(const char* from) {
    const RepoSnap* s = repo_snap();
    if (!s) return;
    s_new_kind = 1;
    s_new_branch[0] = s_new_name[0] = s_new_start[0] = 0;
    s_new_path[0] = s_path_for[0] = 0;
    s_path_auto = true;
    s_open_after = true;
    if (from && from[0]) {
        const u32 li = git_refs_find(&s->refs, from, false);
        if (li != ~0u && branch_free(s, s->refs.branches.data[li])) {
            s_new_kind = 0;
            snprintf(s_new_branch, sizeof(s_new_branch), "%s", from);
        } else {
            snprintf(s_new_start, sizeof(s_new_start), "%s", from);
            // A remote branch without a local one: the new branch takes its name (and tracks it).
            const char* slash = strchr(from, '/');
            if (li == ~0u && slash && git_refs_find(&s->refs, from, true) != ~0u && git_refs_find(&s->refs, slash + 1, false) == ~0u)
                snprintf(s_new_name, sizeof(s_new_name), "%s", slash + 1);
        }
    }
    for (u32 i = 0; !s_new_branch[0] && i < s->refs.branches.count; ++i)      // the combo's first choice
        if (branch_free(s, s->refs.branches.data[i]))
            snprintf(s_new_branch, sizeof(s_new_branch), "%s", git_refs_str(&s->refs, s->refs.branches.data[i].name));
    ui_repo_bind(&s_bind[WD_NEW]);
    s_new_open = true;
}

static void path_picked(void*, const char* path) {
    if (!path || !path[0]) return;
    char leaf[256];
    tb_path_leaf(s_new_path, leaf, sizeof(leaf));
    if (!leaf[0] || !tb_path_join(path, leaf, s_new_path, sizeof(s_new_path))) snprintf(s_new_path, sizeof(s_new_path), "%s", path);
    s_path_auto = false;
}

// "" when a worktree can be created at `path`, else why not.
static const char* path_problem(const char* p) {
    if (!path_is_absolute(p)) return "Use a full path (C:\\...).";
    return tbui_dest_problem(p);
}

static void new_dialog() {
    ui_repo_keep(&s_bind[WD_NEW], &s_new_open);
    if (!ui_modal_begin("##new_worktree", "New worktree", &s_new_open, ui_px(480))) return;
    const RepoSnap* s = repo_snap();
    if (!s) {
        s_new_open = false;
        ui_modal_end();
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    ui_form_hint("A worktree is a second working folder of this repository with another branch checked out: both share the "
                 "commits, branches and stashes.");
    ImGui::PopTextWrapPos();
    ui_form_gap();
    bool any_free = false;
    for (u32 i = 0; i < s->refs.branches.count && !any_free; ++i) any_free = branch_free(s, s->refs.branches.data[i]);
    if (!any_free) s_new_kind = 1;
    char clean[256] = "", label[400], esc[300];
    bool name_ok = true;
    ui_form_label("Branch");
    if (any_free && ImGui::RadioButton("Create a new branch", s_new_kind == 1)) s_new_kind = 1;
    if (s_new_kind == 1) {
        if (any_free) ImGui::Indent(ui_px(26));
        name_ok = branch_name_field("##wt_name", s_new_name, sizeof(s_new_name), clean, sizeof(clean), nullptr);
        const char* cur = repo_branch_name(s);
        snprintf(label, sizeof(label), "Based on %s.", s_new_start[0] ? s_new_start : cur[0] ? cur : "the current commit");
        ui_form_hint(label);
        if (any_free) ImGui::Unindent(ui_px(26));
    }
    if (any_free && ImGui::RadioButton("Check out an existing branch", s_new_kind == 0)) s_new_kind = 0;
    if (s_new_kind == 0) {
        ImGui::Indent(ui_px(26));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##wt_branch", ui_label_esc(s_new_branch, esc, sizeof(esc)))) {
            for (u32 i = 0; i < s->refs.branches.count; ++i) {
                const GitBranch& b = s->refs.branches.data[i];
                if (!branch_free(s, b)) continue;
                const char* name = git_refs_str(&s->refs, b.name);
                ImGui::PushID((int)i);
                if (ImGui::Selectable(ui_label_esc(name, esc, sizeof(esc)), !strcmp(name, s_new_branch)))
                    snprintf(s_new_branch, sizeof(s_new_branch), "%s", name);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ui_form_hint("Branches checked out in a worktree already aren't listed: git allows each in one worktree only.");
        ImGui::Unindent(ui_px(26));
    }
    const char* branch = s_new_kind == 0 ? s_new_branch : clean;
    if (s_path_auto && strcmp(s_path_for, branch)) {
        snprintf(s_path_for, sizeof(s_path_for), "%s", branch);
        if (!nav_wt_default_path(main_top(s), branch, s_new_path, sizeof(s_new_path))) s_new_path[0] = 0;
    }
    ui_form_gap();
    ui_form_label("Folder");
    char before[1024];
    snprintf(before, sizeof(before), "%s", s_new_path);
    if (ui_path_field("##wt_path", "Folder for the worktree", s_new_path, sizeof(s_new_path))) {
        char parent[1024];
        snprintf(parent, sizeof(parent), "%s", main_top(s));
        app_pick_folder("Put the worktree into", tb_path_native(parent), path_picked, nullptr);
    }
    if (strcmp(before, s_new_path)) s_path_auto = false;
    const char* problem = s_new_path[0] ? path_problem(s_new_path) : "";
    if (problem[0] && !s_new_running) ui_form_note(BANNER_ERROR, problem);
    else if (s_new_path[0] && repo_path_under(s_new_path, this_top()))
        ui_form_note(BANNER_WARN, "This folder is inside the working tree: its files show up as changes here unless it is ignored.");
    ui_form_gap();
    ImGui::Checkbox("Open the worktree when it is created", &s_open_after);
    if (s_new_running) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Creating the worktree...");
    }
    static const char* const buttons[] = { "Cancel", "Create worktree" };
    const bool can = branch[0] && name_ok && s_new_path[0] && !problem[0] && !s_new_running;
    if (ui_modal_buttons(buttons, 2, 1, 0, can, false, 1u << 1) == 1 && can) {
        NavWtReq r = {};
        r.op = NAV_WT_ADD;
        r.add_kind = s_new_kind == 0 ? GWA_BRANCH : GWA_NEW_BRANCH;
        snprintf(r.branch, sizeof(r.branch), "%s", branch);
        if (s_new_kind == 1) snprintf(r.start, sizeof(r.start), "%s", s_new_start);
        snprintf(r.path, sizeof(r.path), "%s", s_new_path);
        tb_path_native(r.path);
        s_new_running = wt_start(&r, s_open_after);
    }
    ui_modal_end();
}

// ---- remove -----------------------------------------------------------------------------------------------------------

void worktree_remove_open(const char* path) {
    const RepoSnap* s = repo_snap();
    const GitWt* w = wt_find(s, path);
    if (!w || w->is_main || git_wt_path_same(path, this_top())) return;     // git refuses the main one; not the open one
    snprintf(s_rm_path, sizeof(s_rm_path), "%s", git_wt_str(&s->worktrees, w->path));
    snprintf(s_rm_branch, sizeof(s_rm_branch), "%s", git_wt_str(&s->worktrees, w->branch));
    ui_repo_bind(&s_bind[WD_REMOVE]);
    s_remove_open = true;
}

static void remove_run(bool force) {
    NavWtReq r = {};
    r.op = NAV_WT_REMOVE;
    r.force = force;
    snprintf(r.path, sizeof(r.path), "%s", s_rm_path);
    wt_start(&r, false);
}

static void remove_dialog() {
    ui_repo_keep(&s_bind[WD_REMOVE], &s_remove_open);
    if (!ui_modal_begin("##remove_worktree", "Remove worktree", &s_remove_open, ui_px(460))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Remove the worktree at %s?", s_rm_path);
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    char line[600];
    if (s_rm_branch[0]) snprintf(line, sizeof(line), "Its folder is deleted. The branch %s and its commits stay in the repository.", s_rm_branch);
    else snprintf(line, sizeof(line), "Its folder is deleted. Its commits stay only when a branch or tag points at them (HEAD is detached there).");
    ui_form_hint(line);
    ImGui::PopTextWrapPos();
    static const char* const buttons[] = { "Cancel", "Remove" };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) remove_run(false);
    ui_modal_end();
}

static void force_dialog() {
    ui_repo_keep(&s_bind[WD_FORCE], &s_force_open);
    if (!ui_modal_begin("##force_remove_worktree", "Remove worktree with changes?", &s_force_open, ui_px(460))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("The worktree at %s has uncommitted changes or untracked files.", s_rm_path);
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ui_form_hint("Removing it anyway deletes them for good.");
    ImGui::PopTextWrapPos();
    static const char* const buttons[] = { "Cancel", "Remove anyway" };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) remove_run(true);
    ui_modal_end();
}

void worktree_dialogs() {
    new_dialog();
    remove_dialog();
    force_dialog();
}

// --open worktree-new[:<from>], worktree-remove:<path>, worktree-force:<path>.
bool worktree_dev_open(const char* name) {
    if (!strcmp(name, "worktree-new")) worktree_new_open(nullptr);
    else if (!strncmp(name, "worktree-new:", 13)) worktree_new_open(name + 13);
    else if (!strncmp(name, "worktree-remove:", 16)) worktree_remove_open(name + 16);
    else if (!strncmp(name, "worktree-force:", 15) && repo_snap()) {
        snprintf(s_rm_path, sizeof(s_rm_path), "%s", name + 15);
        ui_repo_bind(&s_bind[WD_FORCE]);
        s_force_open = true;
    } else return false;
    return true;
}
