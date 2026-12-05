// Branch dialogs: switch with uncommitted changes (leave / bring), new / rename / delete (+ remote, force when not
// merged), merge / squash and merge / rebase with a branch chooser and commit counts, update from the default branch.
#include "app/app.h"
#include "app/filter_list.h"
#include "app/modal.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool s_notice_open;
static char s_notice_title[128], s_notice_text[512];

static void notice(const char* title, const char* text) {
    snprintf(s_notice_title, sizeof(s_notice_title), "%s", title);
    snprintf(s_notice_text, sizeof(s_notice_text), "%s", text);
    s_notice_open = true;
}

// ---- running branch operations ----------------------------------------------------------------------------------------

namespace {
struct BranchTask {
    TbBranchReq req;
    GitOpResult res;
    char url[2048];             // remote URL (auth failures)
};
}  // namespace

static bool s_force_open;
static TbBranchReq s_force_req;
static bool s_new_open, s_new_running;
// The repository each dialog was opened on (modal.h): another repository opened under it closes the dialog.
enum { BD_SWITCH, BD_NEW, BD_RENAME, BD_DELETE, BD_FORCE, BD_MERGE, BD_COUNT };
static UiRepoBind s_bind[BD_COUNT];

static void branch_work(TaskCtx* t) {
    BranchTask* b = (BranchTask*)t->user;
    t->ok = tb_branch_run(&b->req, &t->cancel, &b->res, &t->err);
}

static void branch_done(TaskCtx* t) {
    BranchTask* b = (BranchTask*)t->user;
    const TbBranchReq& r = b->req;
    if (r.op == TBB_NEW) s_new_running = false;
    if (t->ok) {
        if (r.op == TBB_NEW) s_new_open = false;
        if (b->res.outcome == GO_CONFLICTS) g_app.tab = TAB_CHANGES;
        else if (b->res.outcome == GO_UP_TO_DATE && (r.op == TBB_MERGE || r.op == TBB_SQUASH || r.op == TBB_UPDATE_DEFAULT))
            notice("Already up to date", "There was nothing to merge: the current branch already has those commits.");
        else if (b->res.outcome == GO_UP_TO_DATE && r.op == TBB_REBASE)
            notice("Already up to date", "The current branch is already based on that branch.");
    } else if (!task_was_cancelled(t)) {
        if (r.op == TBB_DELETE && b->res.fail == GF_NOT_FULLY_MERGED) {
            s_force_req = r;
            s_force_req.switch_first[0] = 0;        // already switched
            s_force_req.force = true;
            ui_repo_bind_path(&s_bind[BD_FORCE], r.repo);
            s_force_open = true;
        } else {
            static const char* const titles[] = { "Creating the branch failed", "Renaming the branch failed", "Deleting the branch failed",
                                                  "Switching branches failed", "Merging failed", "Squash merging failed", "Rebasing failed",
                                                  "Updating from the default branch failed" };
            tbui_show_failure(r.op < ARRAY_COUNT(titles) ? titles[r.op] : "Failed", b->res.fail, t->err.msg, b->url, nullptr);
        }
    }
    free(b);
}

static void branch_start(const TbBranchReq* r, const char* label) {
    const RepoSnap* s = repo_snap();
    BranchTask* b = (BranchTask*)calloc(1, sizeof(BranchTask));
    if (!b) return;
    b->req = *r;
    snprintf(b->req.repo, sizeof(b->req.repo), "%s", repo_path() ? repo_path() : "");
    if (r->remote[0]) {
        snprintf(b->url, sizeof(b->url), "%s", repo_remote_url(s, r->remote));
        tbui_net_for_url(b->url, &b->req.net);
    }
    const TaskDesc d = { label, b->req.repo, TASK_WRITE, branch_work, branch_done, b };
    if (!task_start(&d)) free(b);
    else if (r->op == TBB_NEW) s_new_running = true;
}

// ---- switch -----------------------------------------------------------------------------------------------------------

static bool s_switch_open;
static char s_switch_name[256];
static bool s_switch_remote;
static int s_switch_mode;               // 0 leave, 1 bring

static void switch_run(u8 dirty) {
    TbBranchReq r = {};
    r.op = TBB_SWITCH;
    snprintf(r.name, sizeof(r.name), "%s", s_switch_name);
    r.switch_kind = s_switch_remote ? GSW_TRACK : GSW_BRANCH;
    r.dirty = dirty;
    char label[96];
    snprintf(label, sizeof(label), "Switching to %s", s_switch_name);
    branch_start(&r, label);
}

void branch_switch(const char* name, bool remote_only) {
    const RepoSnap* s = repo_snap();
    if (!s || !name || !name[0]) return;
    snprintf(s_switch_name, sizeof(s_switch_name), "%s", name);
    s_switch_remote = remote_only;
    if (repo_worktree_dirty(s) && !s->status.detached) {
        s_switch_mode = 0;
        ui_repo_bind(&s_bind[BD_SWITCH]);
        s_switch_open = true;
        return;
    }
    switch_run(GDM_BRING);
}

static void switch_dialog() {
    ui_repo_keep(&s_bind[BD_SWITCH], &s_switch_open);
    if (!ui_modal_begin("##switch", "Switch branch", &s_switch_open, ui_px(450))) return;
    const RepoSnap* s = repo_snap();
    const char* cur = s ? repo_branch_name(s) : "";
    const char* target = s_switch_remote && strchr(s_switch_name, '/') ? strchr(s_switch_name, '/') + 1 : s_switch_name;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("You have changes on %s. What would you like to do with them?", cur);
    ImGui::PopTextWrapPos();
    ui_form_gap();
    char label[400], esc[300];
    snprintf(label, sizeof(label), "Leave my changes on %s", ui_label_esc(cur, esc, sizeof(esc)));
    if (ImGui::RadioButton(label, s_switch_mode == 0)) s_switch_mode = 0;
    ImGui::Indent(ui_px(26));
    ui_form_hint("They are stashed and offered back when you return to this branch.");
    ImGui::Unindent(ui_px(26));
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    snprintf(label, sizeof(label), "Bring my changes to %s", ui_label_esc(target, esc, sizeof(esc)));
    if (ImGui::RadioButton(label, s_switch_mode == 1)) s_switch_mode = 1;
    ImGui::Indent(ui_px(26));
    ui_form_hint("They stay in the working files (git refuses when they collide with the other branch).");
    ImGui::Unindent(ui_px(26));
    static const char* const buttons[] = { "Cancel", "Switch branch" };
    if (ui_modal_buttons(buttons, 2, 1, 0) == 1) switch_run(s_switch_mode ? GDM_BRING : GDM_LEAVE);
    ui_modal_end();
}

// ---- name field -----------------------------------------------------------------------------------------------------

// Name input with Desktop's live cleanup note; out = the name that will be used ("" = none). True when usable.
static bool name_field(const char* id, char* buf, u32 cap, char* out, u32 out_cap, const char* except) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint(id, "branch-name", buf, cap);
    tb_branch_name_sanitize(buf, out, out_cap);
    const RepoSnap* s = repo_snap();
    if (buf[0] && strcmp(out, buf)) {
        char line[400];
        snprintf(line, sizeof(line), out[0] ? "Will be created as %s" : "This name can't be used for a branch.", out);
        ui_form_note(out[0] ? BANNER_WARN : BANNER_ERROR, line);
    }
    if (out[0] && s && git_refs_find(&s->refs, out, false) != ~0u && (!except || strcmp(except, out))) {
        char line[400];
        snprintf(line, sizeof(line), "A branch named %s already exists.", out);
        ui_form_note(BANNER_ERROR, line);
        return false;
    }
    return out[0] && tb_branch_name_valid(out) && (!except || strcmp(except, out));
}

// ---- new --------------------------------------------------------------------------------------------------------------

static char s_new_name[256], s_new_start[256];
static int s_new_base;                  // 0 current, 1 default
static int s_new_dirty;                 // 0 bring, 1 leave

void branch_new_open(const char* start) {
    if (!repo_snap()) return;
    s_new_name[0] = 0;
    snprintf(s_new_start, sizeof(s_new_start), "%s", start ? start : "");
    s_new_base = 0;
    s_new_dirty = 0;
    ui_repo_bind(&s_bind[BD_NEW]);
    s_new_open = true;
}

static void new_dialog() {
    ui_repo_keep(&s_bind[BD_NEW], &s_new_open);
    if (!ui_modal_begin("##new_branch", "Create a branch", &s_new_open, ui_px(450))) return;
    const RepoSnap* s = repo_snap();
    if (!s) {
        s_new_open = false;
        ui_modal_end();
        return;
    }
    const char* cur = repo_branch_name(s);
    const char* def = s->default_branch;
    ui_form_label("Name");
    char clean[256];
    const bool ok = name_field("##name", s_new_name, sizeof(s_new_name), clean, sizeof(clean), nullptr);
    ui_form_gap();
    char label[400], esc[300];
    const char* base = s_new_start;
    if (s_new_start[0]) {
        snprintf(label, sizeof(label), "Based on %s.", s_new_start);
        ui_form_hint(label);
    } else if (cur[0] && def[0] && strcmp(cur, def) && git_refs_find(&s->refs, def, false) != ~0u && !s->status.initial) {
        ui_form_label("Based on");
        snprintf(label, sizeof(label), "%s (current branch)", ui_label_esc(cur, esc, sizeof(esc)));
        if (ImGui::RadioButton(label, s_new_base == 0)) s_new_base = 0;
        snprintf(label, sizeof(label), "%s (default branch)", ui_label_esc(def, esc, sizeof(esc)));
        if (ImGui::RadioButton(label, s_new_base == 1)) s_new_base = 1;
        base = s_new_base ? def : "";
    } else {
        snprintf(label, sizeof(label), "Based on %s.", s->status.detached ? "the current commit" : cur);
        ui_form_hint(label);
        base = "";
    }
    const bool dirty = repo_worktree_dirty(s) && !s->status.detached && cur[0];
    if (dirty) {
        ui_form_gap();
        ui_form_label("Your uncommitted changes");
        snprintf(label, sizeof(label), "Bring them to %s", clean[0] ? ui_label_esc(clean, esc, sizeof(esc)) : "the new branch");
        if (ImGui::RadioButton(label, s_new_dirty == 0)) s_new_dirty = 0;
        snprintf(label, sizeof(label), "Leave them on %s", ui_label_esc(cur, esc, sizeof(esc)));
        if (ImGui::RadioButton(label, s_new_dirty == 1)) s_new_dirty = 1;
    }
    if (s_new_running) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Creating the branch...");
    }
    static const char* const buttons[] = { "Cancel", "Create branch" };
    const bool can = ok && !s_new_running;
    if (ui_modal_buttons(buttons, 2, 1, 0, can, false, 1u << 1) == 1 && can) {
        TbBranchReq r = {};
        r.op = TBB_NEW;
        snprintf(r.name, sizeof(r.name), "%s", clean);
        snprintf(r.start, sizeof(r.start), "%s", base);
        r.dirty = dirty && s_new_dirty ? GDM_LEAVE : GDM_BRING;
        char l[96];
        snprintf(l, sizeof(l), "Creating %s", clean);
        branch_start(&r, l);
    }
    ui_modal_end();
}

// ---- rename / delete ------------------------------------------------------------------------------------------------------

static bool s_rename_open, s_delete_open, s_delete_remote;
static char s_rename_from[256], s_rename_to[256], s_delete_name[256];

void branch_rename_open(const char* name) {
    if (!name || !name[0]) return;
    snprintf(s_rename_from, sizeof(s_rename_from), "%s", name);
    snprintf(s_rename_to, sizeof(s_rename_to), "%s", name);
    ui_repo_bind(&s_bind[BD_RENAME]);
    s_rename_open = true;
}

static const GitBranch* local_branch(const RepoSnap* s, const char* name) {
    const u32 i = s ? git_refs_find(&s->refs, name, false) : ~0u;
    return i == ~0u ? nullptr : &s->refs.branches.data[i];
}

static void rename_dialog() {
    ui_repo_keep(&s_bind[BD_RENAME], &s_rename_open);
    if (!ui_modal_begin("##rename_branch", "Rename branch", &s_rename_open, ui_px(450))) return;
    const RepoSnap* s = repo_snap();
    const GitBranch* b = local_branch(s, s_rename_from);
    char clean[256];
    ui_form_label("Name");
    const bool ok = name_field("##name", s_rename_to, sizeof(s_rename_to), clean, sizeof(clean), s_rename_from);
    if (b && b->upstream) {
        ui_form_gap();
        char line[600];
        snprintf(line, sizeof(line), "%s is published to %s. Renaming it here doesn't rename the remote branch: publish it again under "
                                     "the new name (the old remote branch stays until you delete it).",
                 s_rename_from, git_refs_str(&s->refs, b->upstream_name));
        ui_form_note(BANNER_WARN, line);
    }
    static const char* const buttons[] = { "Cancel", "Rename" };
    if (ui_modal_buttons(buttons, 2, 1, 0, ok && b) == 1 && ok && b) {
        TbBranchReq r = {};
        r.op = TBB_RENAME;
        snprintf(r.old_name, sizeof(r.old_name), "%s", s_rename_from);
        snprintf(r.name, sizeof(r.name), "%s", clean);
        branch_start(&r, "Renaming the branch");
    }
    ui_modal_end();
}

void branch_delete_open(const char* name) {
    if (!name || !name[0]) return;
    snprintf(s_delete_name, sizeof(s_delete_name), "%s", name);
    s_delete_remote = false;
    ui_repo_bind(&s_bind[BD_DELETE]);
    s_delete_open = true;
}

// The remote branch a local branch is published to: its upstream, else <main remote>/<name> if it exists.
static bool remote_of(const RepoSnap* s, const GitBranch* b, char* remote, u32 rcap, char* branch, u32 bcap) {
    remote[0] = branch[0] = 0;
    if (!s || !b) return false;
    const char* up = git_refs_str(&s->refs, b->upstream_name);
    const char* rm = git_refs_str(&s->refs, b->remote);
    if (up[0] && rm[0] && !strncmp(up, rm, strlen(rm)) && up[strlen(rm)] == '/' && !b->upstream_gone) {
        snprintf(remote, rcap, "%s", rm);
        snprintf(branch, bcap, "%s", up + strlen(rm) + 1);
        return true;
    }
    const char* main = tbui_main_remote(s);
    char full[600];
    snprintf(full, sizeof(full), "%s/%s", main, git_refs_str(&s->refs, b->name));
    if (main[0] && git_refs_find(&s->refs, full, true) != ~0u) {
        snprintf(remote, rcap, "%s", main);
        snprintf(branch, bcap, "%s", git_refs_str(&s->refs, b->name));
        return true;
    }
    return false;
}

static void delete_dialog() {
    ui_repo_keep(&s_bind[BD_DELETE], &s_delete_open);
    if (!ui_modal_begin("##delete_branch", "Delete branch", &s_delete_open, ui_px(450))) return;
    const RepoSnap* s = repo_snap();
    const GitBranch* b = local_branch(s, s_delete_name);
    char remote[256], rbranch[256];
    const bool published = remote_of(s, b, remote, sizeof(remote), rbranch, sizeof(rbranch));
    const bool current = b && b->is_head;
    const char* def = s ? s->default_branch : "";
    const bool can_switch = !current || (def[0] && strcmp(def, s_delete_name) && local_branch(s, def));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Delete the branch %s?", s_delete_name);
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ui_form_hint("Its commits stay reachable only from other branches (or the reflog) afterwards.");
    char line[600];
    if (current) {
        ui_form_gap();
        if (can_switch) snprintf(line, sizeof(line), "This is the current branch: it switches to %s first (uncommitted changes come along).", def);
        else snprintf(line, sizeof(line), "This is the current branch and there is no default branch to switch to: switch to another branch first.");
        ui_form_note(can_switch ? BANNER_INFO : BANNER_ERROR, line);
    }
    if (published) {
        ui_form_gap();
        char er[200], eb[300];
        snprintf(line, sizeof(line), "Also delete %s/%s from the remote", ui_label_esc(remote, er, sizeof(er)), ui_label_esc(rbranch, eb, sizeof(eb)));
        ImGui::Checkbox(line, &s_delete_remote);
    }
    static const char* const buttons[] = { "Cancel", "Delete" };
    const bool can = b && can_switch;
    if (ui_modal_buttons(buttons, 2, 1, 0, can, true) == 1 && can) {
        TbBranchReq r = {};
        r.op = TBB_DELETE;
        snprintf(r.name, sizeof(r.name), "%s", s_delete_name);
        if (current) snprintf(r.switch_first, sizeof(r.switch_first), "%s", def);
        r.delete_remote = published && s_delete_remote;
        if (r.delete_remote) {
            snprintf(r.remote, sizeof(r.remote), "%s", remote);
            snprintf(r.remote_branch, sizeof(r.remote_branch), "%s", rbranch);
        }
        branch_start(&r, "Deleting the branch");
    }
    ui_modal_end();
}

static void force_delete_dialog() {
    ui_repo_keep(&s_bind[BD_FORCE], &s_force_open);
    if (!ui_modal_begin("##force_delete", "Delete unmerged branch?", &s_force_open, ui_px(450))) return;
    const RepoSnap* s = repo_snap();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("%s has commits that aren't merged into %s. Delete it anyway?", s_force_req.name, s ? repo_branch_name(s) : "the current branch");
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ui_form_hint("Those commits are only kept in the reflog for a while (git gc removes them eventually).");
    static const char* const buttons[] = { "Cancel", "Delete anyway" };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) branch_start(&s_force_req, "Deleting the branch");
    ui_modal_end();
}

// ---- merge / squash / rebase ----------------------------------------------------------------------------------------------

static bool s_merge_open;
static u8 s_merge_op;
static FilterListState s_merge_fl;
static Vec<u32> s_merge_rows;           // branch indices (locals, then remotes), current excluded
static char s_merge_pick[256];
static u32 s_ab_token;
static char s_ab_for[256];
static bool s_ab_loading, s_ab_ok;
static u32 s_ab_ahead, s_ab_behind;     // current vs picked

namespace {
struct AheadBehindReq {
    u32 token;
    char repo[1024];
    char a[256], b[256];
    u32 ahead, behind;
};
}  // namespace

static void ab_work(TaskCtx* t) {
    AheadBehindReq* r = (AheadBehindReq*)t->user;
    t->ok = git_ahead_behind(r->repo, r->a, r->b, &r->ahead, &r->behind, &t->err);
}

static void ab_done(TaskCtx* t) {
    AheadBehindReq* r = (AheadBehindReq*)t->user;
    if (r->token == s_ab_token) {
        s_ab_loading = false;
        s_ab_ok = t->ok;
        s_ab_ahead = r->ahead;
        s_ab_behind = r->behind;
    }
    free(r);
}

void branch_merge_open(u8 op, const char* preselect) {
    const RepoSnap* s = repo_snap();
    if (!s || s->status.detached || s->status.initial) return;
    s_merge_op = op;
    snprintf(s_merge_pick, sizeof(s_merge_pick), "%s", preselect ? preselect : "");
    if (!preselect && s->default_branch[0] && strcmp(s->default_branch, repo_branch_name(s))) snprintf(s_merge_pick, sizeof(s_merge_pick), "%s", s->default_branch);
    s_ab_for[0] = 0;
    filter_list_reset(&s_merge_fl);
    ui_repo_bind(&s_bind[BD_MERGE]);
    s_merge_open = true;
}

static void merge_item(void*, u32 row, FilterListItem* out) {
    const RepoSnap* s = repo_snap();
    const GitBranch& b = s->refs.branches.data[s_merge_rows.data[row]];
    static char ago[64];
    out->label = git_refs_str(&s->refs, b.name);
    out->detail = ui_time_ago(b.committer_time, ago, sizeof(ago));
    out->section = b.remote_branch ? 1 : 0;
    out->icon = ICON_BRANCH;
    out->current = !strcmp(out->label, s_merge_pick);
}

static void merge_dialog() {
    static const char* const titles[] = { "Merge into", "Squash and merge into", "Rebase" };
    const u8 kind = s_merge_op == TBB_SQUASH ? 1 : s_merge_op == TBB_REBASE ? 2 : 0;
    const RepoSnap* s = repo_snap();
    const char* cur = s ? repo_branch_name(s) : "";
    char title[400], esc[300];
    snprintf(title, sizeof(title), "%s %s##merge", titles[kind], ui_label_esc(cur, esc, sizeof(esc)));
    ui_repo_keep(&s_bind[BD_MERGE], &s_merge_open);
    if (!ui_modal_begin("##merge", title, &s_merge_open, ui_px(480))) return;
    if (!s) {
        s_merge_open = false;
        ui_modal_end();
        return;
    }
    s_merge_rows.count = 0;
    for (u32 pass = 0; pass < 2; ++pass)
        for (u32 i = 0; i < s->refs.branches.count; ++i) {
            const GitBranch& b = s->refs.branches.data[i];
            if (b.is_head || b.remote_branch != (pass == 1)) continue;
            vec_push(&s_merge_rows, i);
        }
    static const char* const sections[] = { "Branches", "Remote branches" };
    ui_form_hint(kind == 2 ? "Choose the branch to rebase onto:" : "Choose the branch to merge from:");
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    const FilterListDesc d = { s_merge_rows.count, merge_item, nullptr, sections, 2, "Filter branches", "No other branches.", ui_px(260) };
    const i32 row = filter_list_draw("##merge_list", &s_merge_fl, &d, ImGui::GetContentRegionAvail().x);
    if (row >= 0 && (u32)row < s_merge_rows.count) snprintf(s_merge_pick, sizeof(s_merge_pick), "%s", git_refs_str(&s->refs, s->refs.branches.data[s_merge_rows.data[row]].name));
    // Commit counts between the current branch and the pick.
    const bool picked = s_merge_pick[0] && (git_refs_find(&s->refs, s_merge_pick, false) != ~0u || git_refs_find(&s->refs, s_merge_pick, true) != ~0u);
    if (picked && strcmp(s_ab_for, s_merge_pick) && repo_path()) {
        snprintf(s_ab_for, sizeof(s_ab_for), "%s", s_merge_pick);
        AheadBehindReq* r = (AheadBehindReq*)calloc(1, sizeof(AheadBehindReq));
        if (r) {
            r->token = ++s_ab_token;
            snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
            snprintf(r->a, sizeof(r->a), "%s", cur);
            snprintf(r->b, sizeof(r->b), "%s", s_merge_pick);
            const TaskDesc td = { "Counting commits", "", TASK_READ, ab_work, ab_done, r };
            if (task_start(&td)) s_ab_loading = true;
            else free(r);
        }
    }
    ImGui::Dummy(ImVec2(0.0f, ui_px(6)));
    char line[700];
    bool nothing = false;
    if (!picked) {
        ui_form_hint("No branch chosen.");
    } else if (s_ab_loading || !s_ab_ok) {
        ui_form_hint(s_ab_loading ? "Counting commits..." : "");
    } else if (kind == 2) {
        nothing = s_ab_behind == 0;
        if (nothing) snprintf(line, sizeof(line), "%s is already based on %s.", cur, s_merge_pick);
        else snprintf(line, sizeof(line), "This will update %s by applying its %u commit%s on top of %s (%u new commit%s there).", cur, s_ab_ahead,
                      s_ab_ahead == 1 ? "" : "s", s_merge_pick, s_ab_behind, s_ab_behind == 1 ? "" : "s");
        ui_form_note(nothing ? BANNER_INFO : BANNER_SUCCESS, line);
    } else {
        nothing = s_ab_behind == 0;
        if (nothing) snprintf(line, sizeof(line), "%s is already up to date with %s.", cur, s_merge_pick);
        else if (kind == 1) snprintf(line, sizeof(line), "This will squash %u commit%s from %s into one new commit on %s.", s_ab_behind, s_ab_behind == 1 ? "" : "s", s_merge_pick, cur);
        else snprintf(line, sizeof(line), "This will merge %u commit%s from %s into %s.", s_ab_behind, s_ab_behind == 1 ? "" : "s", s_merge_pick, cur);
        ui_form_note(nothing ? BANNER_INFO : BANNER_SUCCESS, line);
    }
    const bool dirty = repo_worktree_dirty(s);
    if (dirty && kind == 2) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_form_note(BANNER_WARN, "Rebasing needs a clean working tree: commit or stash your changes first.");
    }
    char button[600];
    if (kind == 2) snprintf(button, sizeof(button), "Rebase %s onto %s", cur, picked ? s_merge_pick : "...");
    else if (kind == 1) snprintf(button, sizeof(button), "Squash and merge %s into %s", picked ? s_merge_pick : "...", cur);
    else snprintf(button, sizeof(button), "Merge %s into %s", picked ? s_merge_pick : "...", cur);
    const char* buttons[] = { "Cancel", button };
    const bool can = picked && !nothing && !(dirty && kind == 2);
    if (ui_modal_buttons(buttons, 2, 1, 0, can) == 1 && can) {
        TbBranchReq r = {};
        r.op = s_merge_op;
        snprintf(r.name, sizeof(r.name), "%s", s_merge_pick);
        if (const GitRepoInfo* info = repo_info()) snprintf(r.git_dir, sizeof(r.git_dir), "%s", git_repo_str(info, info->git_dir));
        branch_start(&r, kind == 2 ? "Rebasing" : "Merging");
    }
    ui_modal_end();
}

// ---- per frame + commands -------------------------------------------------------------------------------------------------

void branch_dialogs() {
    switch_dialog();
    new_dialog();
    rename_dialog();
    delete_dialog();
    force_delete_dialog();
    merge_dialog();
    if (ui_modal_begin("##notice", s_notice_title, &s_notice_open, ui_px(400))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(s_notice_text);
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "OK" };
        ui_modal_buttons(buttons, 1, 0, 0);
        ui_modal_end();
    }
}

void cmd_new_branch() { branch_new_open(nullptr); }

void cmd_rename_branch() {
    const RepoSnap* s = repo_snap();
    if (s && !s->status.detached && !s->status.initial) branch_rename_open(repo_branch_name(s));
}

void cmd_delete_branch() {
    const RepoSnap* s = repo_snap();
    if (s && !s->status.detached && !s->status.initial) branch_delete_open(repo_branch_name(s));
}

void cmd_update_from_default() {
    const RepoSnap* s = repo_snap();
    if (!s || s->status.detached || s->status.initial) return;
    // Forks contributing to their parent update from upstream's default branch.
    const RepoGitHub* gh = repo_github();
    const bool parent = gh->has_info && gh->info.fork && gh->fork_behavior == TBF_PARENT && git_remotes_find(&s->remotes, "upstream") != ~0u;
    TbBranchReq r = {};
    r.op = TBB_UPDATE_DEFAULT;
    snprintf(r.remote, sizeof(r.remote), "%s", parent ? "upstream" : tbui_main_remote(s));
    snprintf(r.remote_branch, sizeof(r.remote_branch), "%s", parent && gh->info.parent.default_branch[0] ? gh->info.parent.default_branch : s->default_branch);
    if (!r.remote_branch[0]) {
        notice("No default branch", "This repository has no default branch to update from.");
        return;
    }
    if (!r.remote[0] && !strcmp(r.remote_branch, repo_branch_name(s))) {
        notice("Already on the default branch", "You are on the default branch: use Pull to get its latest commits.");
        return;
    }
    if (r.remote[0] && !strcmp(r.remote, tbui_main_remote(s)) && !strcmp(r.remote_branch, repo_branch_name(s))) {
        notice("Already on the default branch", "You are on the default branch: use Pull to get its latest commits.");
        return;
    }
    r.fetch_first = r.remote[0] != 0;
    char label[96];
    snprintf(label, sizeof(label), "Updating from %s", r.remote_branch);
    branch_start(&r, label);
}

void cmd_merge_into_current() { branch_merge_open(TBB_MERGE, nullptr); }
void cmd_squash_merge() { branch_merge_open(TBB_SQUASH, nullptr); }
void cmd_rebase_current() { branch_merge_open(TBB_REBASE, nullptr); }

bool branch_dev_open(const char* name) {
    const RepoSnap* s = repo_snap();
    if (!strcmp(name, "new-branch")) branch_new_open(nullptr);
    else if (!strcmp(name, "rename-branch")) cmd_rename_branch();
    else if (!strcmp(name, "delete-branch")) cmd_delete_branch();
    else if (!strcmp(name, "merge")) cmd_merge_into_current();
    else if (!strcmp(name, "squash")) cmd_squash_merge();
    else if (!strcmp(name, "rebase")) cmd_rebase_current();
    else if (!strcmp(name, "switch-changes") && s) {
        snprintf(s_switch_name, sizeof(s_switch_name), "%s", s->default_branch[0] ? s->default_branch : "main");
        s_switch_remote = false;
        ui_repo_bind(&s_bind[BD_SWITCH]);
        s_switch_open = true;
    } else if (!strncmp(name, "run-new-branch:", 15) && s) {      // live: new branch, leaving changes behind
        TbBranchReq r = {};
        r.op = TBB_NEW;
        snprintf(r.name, sizeof(r.name), "%s", name + 15);
        r.dirty = GDM_LEAVE;
        branch_start(&r, "Creating the branch");
    } else if (!strncmp(name, "run-switch:", 11) && s) {
        snprintf(s_switch_name, sizeof(s_switch_name), "%s", name + 11);
        s_switch_remote = strchr(name + 11, '/') && git_refs_find(&s->refs, name + 11, true) != ~0u;
        switch_run(GDM_LEAVE);
    } else if (!strcmp(name, "force-delete") && s) {
        s_force_req = {};
        s_force_req.op = TBB_DELETE;
        snprintf(s_force_req.name, sizeof(s_force_req.name), "experiment");
        ui_repo_bind(&s_bind[BD_FORCE]);
        s_force_open = true;
    } else return false;
    return true;
}
