// The commit context menu of the History / compare lists and its dialogs (create branch / tag, delete tag,
// cherry-pick onto a branch, reset, checkout, confirmations), running every change as a write task.
#include "app/app.h"
#include "app/filter_list.h"
#include "app/history.h"
#include "app/modal.h"
#include "app/repo.h"
#include "app/shell_quote.h"
#include "app/tasks.h"
#include "app/views.h"
#include "app/widgets.h"
#include "gh/remote_url.h"
#include "git/merge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- running operations -------------------------------------------------------------------------------------------

namespace {
struct HistOpReq {
    HistOp op;
    char repo[1024];
    GitOpResult res;
};
}  // namespace

static char s_notice[512];

void history_notice(const char* text) { snprintf(s_notice, sizeof(s_notice), "%s", text ? text : ""); }

void history_notice_draw() {
    if (!s_notice[0]) return;
    if (ui_banner("##hist_notice", BANNER_INFO, s_notice, nullptr, 0, true) == BANNER_CLOSE) s_notice[0] = 0;
}

static void op_work(TaskCtx* t) {
    HistOpReq* r = (HistOpReq*)t->user;
    t->ok = hist_op_run(r->repo, &r->op, &r->res, &t->err);
}

// The failing command for the error dialog, names quoted for a shell (shell_quote.h). False when it doesn't fit.
static bool op_command(const HistOp* op, char* out, u32 cap) {
    static const char* const reset_modes[] = { "--soft", "--mixed", "--hard" };
    char short_sha[11], sha[48], name[1100];
    snprintf(short_sha, sizeof(short_sha), "%s", op->sha);
    sh_quote_arg(short_sha, sha, sizeof(sha));
    sh_quote_arg(op->name, name, sizeof(name));
    if (op->name[0] && !name[0]) return false;
    int n;
    switch (op->kind) {
        case HOP_REVERT: n = snprintf(out, cap, "git revert --no-edit %s", sha); break;
        case HOP_CREATE_BRANCH: n = snprintf(out, cap, "git %s %s %s", op->checkout ? "switch -c" : "branch", name, sha); break;
        case HOP_CREATE_TAG: n = snprintf(out, cap, "git tag %s%s %s", op->message[0] ? "-a " : "", name, sha); break;
        case HOP_DELETE_TAG: n = snprintf(out, cap, "git tag -d %s", name); break;
        case HOP_CHERRY_PICK:
            if (strcmp(op->name, op->current) != 0) n = snprintf(out, cap, "git switch %s && git cherry-pick %s", name, sha);
            else n = snprintf(out, cap, "git cherry-pick %s", sha);
            break;
        case HOP_RESET: n = snprintf(out, cap, "git reset %s %s", reset_modes[op->reset_mode < 3 ? op->reset_mode : 1], sha); break;
        case HOP_CHECKOUT: n = snprintf(out, cap, "git switch --detach %s", sha); break;
        case HOP_MERGE: n = snprintf(out, cap, "git merge --no-edit %s", name); break;
        case HOP_SQUASH: n = snprintf(out, cap, "git merge --squash %s", name); break;
        case HOP_REBASE: n = snprintf(out, cap, "git rebase %s", name); break;
        default: n = snprintf(out, cap, "git"); break;
    }
    return n > 0 && (u32)n < cap;
}

static void op_done(TaskCtx* t) {
    HistOpReq* r = (HistOpReq*)t->user;
    const HistOp& op = r->op;
    char text[700];
    if (!t->ok) {
        if (!task_was_cancelled(t)) {
            char cmd[1400];
            const bool has_cmd = op_command(&op, cmd, sizeof(cmd));
            const char* msg = t->err.msg;
            if (op.kind == HOP_CHERRY_PICK && r->res.fail == GF_DIRTY)
                msg = "You have uncommitted changes. Commit, stash or discard them before cherry-picking onto another branch.";
            ui_error_show(hist_op_fail_title(op.kind), msg, has_cmd ? cmd : nullptr);
        }
    } else if (r->res.outcome == GO_CONFLICTS) {
        snprintf(text, sizeof(text), "%s stopped with conflicts: resolve them in the Changes tab, then continue (or abort).",
                 hist_op_label(op.kind));
        history_notice(text);
        g_app.tab = TAB_CHANGES;
    } else {
        switch (op.kind) {
            case HOP_CHERRY_PICK:
                snprintf(text, sizeof(text), "Copied commit %.7s onto %s.", op.sha, op.name);
                history_notice(text);
                break;
            case HOP_CREATE_TAG:
                snprintf(text, sizeof(text), "Created tag %s on %.7s (not pushed yet).", op.name, op.sha);
                history_notice(text);
                break;
            case HOP_SQUASH:
                if (r->res.outcome == GO_UP_TO_DATE) {
                    history_notice("Already up to date: nothing to squash.");
                } else {
                    snprintf(text, sizeof(text), "The changes of %s are staged: commit them in the Changes tab.", op.name);
                    history_notice(text);
                    g_app.tab = TAB_CHANGES;
                    commit_box_prefill_squash();
                }
                break;
            case HOP_MERGE:
            case HOP_REBASE:
                if (r->res.outcome == GO_UP_TO_DATE) history_notice("Already up to date.");
                else compare_close();
                break;
            default: break;
        }
    }
    free(r);
}

void history_run_op(const HistOp* op) {
    const char* repo = repo_path();
    if (!repo) return;
    HistOpReq* r = (HistOpReq*)calloc(1, sizeof(HistOpReq));
    if (!r) return;
    r->op = *op;
    snprintf(r->repo, sizeof(r->repo), "%s", repo);
    s_notice[0] = 0;
    const TaskDesc d = { hist_op_label(op->kind), repo, TASK_WRITE, op_work, op_done, r };
    if (!task_start(&d)) {
        free(r);
        ui_error_show(hist_op_fail_title(op->kind), "Too many tasks are pending: try again in a moment.", nullptr);
    }
}

bool history_ops_blocked() {
    const RepoSnap* s = repo_snap();
    return !s || s->state.op != GIT_OP_NONE || s->status.conflicted;
}

// ---- dialogs ------------------------------------------------------------------------------------------------------

namespace {
struct HistDialogs {
    HistOp op;                  // prepared by the menu: sha (+ tag name for delete)
    UiRepoBind repo;            // the repository `op` is of
    char subject[160];          // of the commit, for the dialog text
    bool branch_open, tag_open, delete_tag_open, cherry_open, reset_open, checkout_open, confirm_open;
    bool focus_input;
    char name[256];
    char message[2048];
    bool checkout;
    int reset_mode;
    bool hard_ok;
    bool pushed;                // the commit is on the remote (reset warning)
    FilterListState branches;
    Vec<u32> branch_rows;       // local branch indices into the snapshot's refs
    // confirm
    char title[128], text[1024], button[64];
    bool danger;
};
}  // namespace
static HistDialogs s_dlg;

static void prepare(const GitLog* log, const GitCommit* c) {
    s_dlg.op = {};
    ui_repo_bind(&s_dlg.repo);
    snprintf(s_dlg.op.sha, sizeof(s_dlg.op.sha), "%s", git_log_str(log, c->sha));
    snprintf(s_dlg.subject, sizeof(s_dlg.subject), "%s", git_log_str(log, c->subject));
    if (const RepoSnap* s = repo_snap()) snprintf(s_dlg.op.current, sizeof(s_dlg.op.current), "%s", repo_branch_name(s));
}

static void commit_line() {
    ImGui::PushFont(g_fonts.mono, 0.0f);
    ImGui::TextColored(g_pal.on_surface_variant, "%.7s", s_dlg.op.sha);
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(s_dlg.subject[0] ? s_dlg.subject : "(no message)");
    ImGui::PopTextWrapPos();
}

static bool branch_exists(const char* name) {
    const RepoSnap* s = repo_snap();
    return s && git_refs_find(&s->refs, name, false) != ~0u;
}

static bool tag_exists(const char* name) {
    const RepoSnap* s = repo_snap();
    for (u32 i = 0; s && i < s->tags.tags.count; ++i)
        if (!strcmp(git_tags_str(&s->tags, s->tags.tags.data[i].name), name)) return true;
    return false;
}

static void open_branch_dialog() {
    s_dlg.name[0] = 0;
    s_dlg.checkout = true;
    s_dlg.focus_input = true;
    s_dlg.branch_open = true;
}

static void open_tag_dialog() {
    s_dlg.name[0] = 0;
    s_dlg.message[0] = 0;
    s_dlg.focus_input = true;
    s_dlg.tag_open = true;
}

static void open_cherry_dialog() {
    filter_list_reset(&s_dlg.branches);
    s_dlg.cherry_open = true;
}

static void open_reset_dialog(bool pushed) {
    s_dlg.reset_mode = GRESET_MIXED;
    s_dlg.hard_ok = false;
    s_dlg.pushed = pushed;
    s_dlg.reset_open = true;
}

// A name input with the sanitized result below it when that differs. Returns the sanitized name in `out`.
static void name_input(const char* label, char* out, u32 cap) {
    ImGui::TextUnformatted(label);
    if (s_dlg.focus_input) {
        ImGui::SetKeyboardFocusHere();
        s_dlg.focus_input = false;
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##name", s_dlg.name, sizeof(s_dlg.name));
    hist_sanitize_ref_name(s_dlg.name, out, cap);
    if (s_dlg.name[0] && strcmp(out, s_dlg.name) != 0) {
        if (out[0]) ImGui::TextColored(g_pal.warn, "Will be created as %s", out);
        else ImGui::TextColored(g_pal.error, "That isn't a valid name.");
    }
}

static void branch_dialog() {
    if (!ui_modal_begin("##hist_branch", "Create a branch", &s_dlg.branch_open, ui_px(420))) return;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(4)));
    ImGui::TextColored(g_pal.on_surface_variant, "Based on commit");
    commit_line();
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    char name[256];
    name_input("Name", name, sizeof(name));
    const bool exists = name[0] && branch_exists(name);
    if (exists) ImGui::TextColored(g_pal.error, "A branch named %s already exists.", name);
    ImGui::Checkbox("Switch to the new branch", &s_dlg.checkout);
    ImGui::PopStyleVar();
    static const char* const buttons[] = { "Cancel", "Create branch" };
    if (ui_modal_buttons(buttons, 2, 1, 0, name[0] && !exists) == 1) {
        HistOp op = s_dlg.op;
        op.kind = HOP_CREATE_BRANCH;
        op.checkout = s_dlg.checkout;
        snprintf(op.name, sizeof(op.name), "%s", name);
        history_run_op(&op);
    }
    ui_modal_end();
}

static void tag_dialog() {
    if (!ui_modal_begin("##hist_tag", "Create a tag", &s_dlg.tag_open, ui_px(420))) return;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(4)));
    ImGui::TextColored(g_pal.on_surface_variant, "On commit");
    commit_line();
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    char name[256];
    name_input("Name", name, sizeof(name));
    const bool exists = name[0] && tag_exists(name);
    if (exists) ImGui::TextColored(g_pal.error, "A tag named %s already exists.", name);
    ImGui::TextUnformatted("Message");
    ImGui::SameLine();
    ImGui::TextColored(g_pal.on_surface_variant, "(optional: makes an annotated tag)");
    ImGui::InputTextMultiline("##message", s_dlg.message, sizeof(s_dlg.message), ImVec2(-FLT_MIN, floorf(ImGui::GetTextLineHeight() * 3.0f + ImGui::GetStyle().FramePadding.y * 2.0f)),
                              ImGuiInputTextFlags_WordWrap);
    ImGui::PopStyleVar();
    static const char* const buttons[] = { "Cancel", "Create tag" };
    if (ui_modal_buttons(buttons, 2, 1, 0, name[0] && !exists) == 1) {
        HistOp op = s_dlg.op;
        op.kind = HOP_CREATE_TAG;
        snprintf(op.name, sizeof(op.name), "%s", name);
        snprintf(op.message, sizeof(op.message), "%s", s_dlg.message);
        history_run_op(&op);
    }
    ui_modal_end();
}

static void delete_tag_dialog() {
    if (!ui_modal_begin("##hist_deltag", "Delete tag", &s_dlg.delete_tag_open, ui_px(400))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Delete the tag %s?", s_dlg.op.name);
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ImGui::TextColored(g_pal.on_surface_variant, "Only the local tag is deleted: a tag that was pushed stays on the remote.");
    ImGui::PopTextWrapPos();
    static const char* const buttons[] = { "Cancel", "Delete" };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, true) == 1) {
        HistOp op = s_dlg.op;
        op.kind = HOP_DELETE_TAG;
        history_run_op(&op);
    }
    ui_modal_end();
}

static void cherry_item(void*, u32 i, FilterListItem* out) {
    const RepoSnap* s = repo_snap();
    const GitBranch& b = s->refs.branches.data[s_dlg.branch_rows.data[i]];
    static char ago[64];
    out->label = git_refs_str(&s->refs, b.name);
    out->detail = ui_time_ago(b.committer_time, ago, sizeof(ago));
    out->section = 0;
    out->icon = ICON_BRANCH;
    out->current = b.is_head;
}

static void cherry_dialog() {
    if (!ui_modal_begin("##hist_cherry", "Cherry-pick onto a branch", &s_dlg.cherry_open, ui_px(420))) return;
    const RepoSnap* s = repo_snap();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(4)));
    ImGui::TextColored(g_pal.on_surface_variant, "Copy this commit onto the chosen branch (it becomes the current branch):");
    commit_line();
    s_dlg.branch_rows.count = 0;
    for (u32 i = 0; s && i < s->refs.branches.count; ++i)
        if (!s->refs.branches.data[i].remote_branch) vec_push(&s_dlg.branch_rows, i);
    static const char* const sections[] = { "Branches" };
    const FilterListDesc d = { s ? s_dlg.branch_rows.count : 0, cherry_item, nullptr, sections, 1, "Filter branches", "No branches match.", ui_px(200) };
    const i32 pick = filter_list_draw("##cherry_branches", &s_dlg.branches, &d, ImGui::GetContentRegionAvail().x);
    ImGui::PopStyleVar();
    if (pick >= 0 && s) {
        HistOp op = s_dlg.op;
        op.kind = HOP_CHERRY_PICK;
        snprintf(op.name, sizeof(op.name), "%s", git_refs_str(&s->refs, s->refs.branches.data[s_dlg.branch_rows.data[pick]].name));
        history_run_op(&op);
        s_dlg.cherry_open = false;
    }
    static const char* const buttons[] = { "Cancel" };
    ui_modal_buttons(buttons, 1, -1, 0);
    ui_modal_end();
}

static void reset_dialog() {
    if (!ui_modal_begin("##hist_reset", "Reset to commit", &s_dlg.reset_open, ui_px(480))) return;
    const RepoSnap* s = repo_snap();
    const char* branch = s ? repo_branch_name(s) : "";
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(4)));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text("Move %s to this commit. The commits after it are no longer on the branch.", branch[0] ? branch : "HEAD");
    commit_line();
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    ImGui::RadioButton("Soft: keep their changes staged", &s_dlg.reset_mode, GRESET_SOFT);
    ImGui::RadioButton("Mixed: keep their changes in the working tree, unstaged", &s_dlg.reset_mode, GRESET_MIXED);
    ImGui::RadioButton("Hard: discard their changes and all uncommitted changes", &s_dlg.reset_mode, GRESET_HARD);
    if (s_dlg.pushed)
        ImGui::TextColored(g_pal.warn, "This commit has been pushed. Commits after it that are pushed stay on the remote; pushing the "
                                       "branch afterwards needs a force push.");
    const bool hard = s_dlg.reset_mode == GRESET_HARD;
    if (hard) {
        ImGui::TextColored(g_pal.error, "A hard reset permanently discards uncommitted changes. Commits after this one can only be "
                                        "recovered from the reflog.");
        ImGui::Checkbox("I understand, discard everything", &s_dlg.hard_ok);
    }
    ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    static const char* const buttons[] = { "Cancel", "Reset" };
    if (ui_modal_buttons(buttons, 2, 1, 0, !hard || s_dlg.hard_ok, hard) == 1) {
        HistOp op = s_dlg.op;
        op.kind = HOP_RESET;
        op.reset_mode = (u8)s_dlg.reset_mode;
        history_run_op(&op);
    }
    ui_modal_end();
}

static void checkout_dialog() {
    if (!ui_modal_begin("##hist_checkout", "Check out commit", &s_dlg.checkout_open, ui_px(440))) return;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(4)));
    commit_line();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted("HEAD will be detached at this commit: new commits made there belong to no branch until you create one.");
    ImGui::TextColored(g_pal.on_surface_variant, "Uncommitted changes are carried along when they don't collide with the commit.");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    static const char* const buttons[] = { "Cancel", "Check out" };
    if (ui_modal_buttons(buttons, 2, 1, 0) == 1) {
        HistOp op = s_dlg.op;
        op.kind = HOP_CHECKOUT;
        history_run_op(&op);
    }
    ui_modal_end();
}

void history_confirm_op(const HistOp* op, const char* title, const char* text, const char* button, bool danger) {
    s_dlg.op = *op;
    ui_repo_bind(&s_dlg.repo);
    snprintf(s_dlg.title, sizeof(s_dlg.title), "%s", title);
    snprintf(s_dlg.text, sizeof(s_dlg.text), "%s", text);
    snprintf(s_dlg.button, sizeof(s_dlg.button), "%s", button);
    s_dlg.danger = danger;
    s_dlg.confirm_open = true;
}

static void confirm_dialog() {
    char title[160];
    snprintf(title, sizeof(title), "%s##hist_confirm", s_dlg.title);
    if (!ui_modal_begin("##hist_confirm", title, &s_dlg.confirm_open, ui_px(440))) return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(s_dlg.text);
    ImGui::PopTextWrapPos();
    const char* buttons[] = { "Cancel", s_dlg.button };
    if (ui_modal_buttons(buttons, 2, 1, 0, true, s_dlg.danger) == 1) history_run_op(&s_dlg.op);
    ui_modal_end();
}

void history_dialogs() {
    if (!ui_repo_bound(&s_dlg.repo))        // another repository opened under the dialog: its commit isn't there
        s_dlg.branch_open = s_dlg.tag_open = s_dlg.delete_tag_open = s_dlg.cherry_open = s_dlg.reset_open = s_dlg.checkout_open =
            s_dlg.confirm_open = false;
    branch_dialog();
    tag_dialog();
    delete_tag_dialog();
    cherry_dialog();
    reset_dialog();
    checkout_dialog();
    confirm_dialog();
}

// ---- context menu ---------------------------------------------------------------------------------------------------

static bool github_commit_url(const char* sha, char* out, u32 cap) {
    const RepoGitHub* gh = repo_github();
    if (!gh->parsed || !gh->is_github) return false;
    char base[600];
    if (!gh_url_html(gh->url.host, gh->url.owner, gh->url.name, base, sizeof(base))) return false;
    return snprintf(out, cap, "%s/commit/%s", base, sha) < (int)cap;
}

void history_commit_menu(const HistMenuCtx* m) {
    const GitLog* log = m->log;
    const GitCommit* c = m->c;
    const char* sha = git_log_str(log, c->sha);
    const bool blocked = history_ops_blocked();
    ImGui::PushFont(g_fonts.mono, 0.0f);
    ImGui::TextDisabled("%.7s", sha);
    ImGui::PopFont();
    ImGui::Separator();
    const RepoSnap* snap = repo_snap();
    if (snap && !snap->status.detached && !strcmp(sha, git_status_str(&snap->status, snap->status.branch_oid))) {
        const bool pushed = snap->has_upstream && !git_str_list_contains(&snap->unpushed, sha);     // as the commit box
        if (ImGui::MenuItem("Amend commit\xE2\x80\xA6", nullptr, false, !pushed && !blocked)) commit_box_amend();
        if (pushed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            theme_tooltip("This commit is already pushed: amend it from the Changes tab (it then needs a force push).");
        ImGui::Separator();
    }
    if (ImGui::MenuItem("Revert changes in commit", nullptr, false, m->on_head && !blocked)) {
        prepare(log, c);
        s_dlg.op.kind = HOP_REVERT;
        history_run_op(&s_dlg.op);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Create branch from commit\xE2\x80\xA6", nullptr, false, !blocked)) {
        prepare(log, c);
        open_branch_dialog();
    }
    if (ImGui::MenuItem("Create tag\xE2\x80\xA6", nullptr, false, !blocked)) {
        prepare(log, c);
        open_tag_dialog();
    }
    u32 tags = 0;
    for (u32 i = 0; i < c->ref_count && c->ref_first + i < log->refs.count; ++i) {
        const GitCommitRef& r = log->refs.data[c->ref_first + i];
        if (r.kind != GIT_REF_TAG || tags >= 6) continue;
        ++tags;
        char label[300];
        char esc[260];
        snprintf(label, sizeof(label), "Delete tag %s\xE2\x80\xA6##del%u", ui_label_esc(git_log_str(log, r.name), esc, sizeof(esc)), i);
        if (ImGui::MenuItem(label, nullptr, false, !blocked)) {
            prepare(log, c);
            snprintf(s_dlg.op.name, sizeof(s_dlg.op.name), "%s", git_log_str(log, r.name));
            s_dlg.delete_tag_open = true;
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Cherry-pick onto\xE2\x80\xA6", nullptr, false, !blocked)) {
        prepare(log, c);
        open_cherry_dialog();
    }
    if (ImGui::MenuItem("Reset to commit\xE2\x80\xA6", nullptr, false, m->on_head && !blocked)) {
        prepare(log, c);
        const RepoSnap* s = repo_snap();
        open_reset_dialog(s && s->status.upstream && !m->unpushed);
    }
    if (ImGui::MenuItem("Check out commit\xE2\x80\xA6", nullptr, false, !blocked)) {
        prepare(log, c);
        s_dlg.checkout_open = true;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Copy SHA")) ImGui::SetClipboardText(sha);
    for (u32 i = 0; i < c->ref_count && c->ref_first + i < log->refs.count; ++i) {
        const GitCommitRef& r = log->refs.data[c->ref_first + i];
        if (r.kind != GIT_REF_TAG) continue;
        char label[300];
        char esc[260];
        snprintf(label, sizeof(label), "Copy tag %s##copy%u", ui_label_esc(git_log_str(log, r.name), esc, sizeof(esc)), i);
        if (ImGui::MenuItem(label)) ImGui::SetClipboardText(git_log_str(log, r.name));
    }
    char url[1024];
    const bool gh = github_commit_url(sha, url, sizeof(url));
    if (gh || repo_github()->parsed) {
        ImGui::Separator();
        if (ImGui::MenuItem("View on GitHub", nullptr, false, gh && !m->unpushed)) app_open_url(url);
        if (gh && m->unpushed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) theme_tooltip("This commit isn't pushed yet.");
    }
}

void history_dev_dialog(const char* name, const GitLog* log, const GitCommit* c) {
    prepare(log, c);
    if (!strcmp(name, "branch")) open_branch_dialog();
    else if (!strcmp(name, "tag")) open_tag_dialog();
    else if (!strcmp(name, "cherry")) open_cherry_dialog();
    else if (!strcmp(name, "reset")) open_reset_dialog(true);
    else if (!strcmp(name, "reset-hard")) { open_reset_dialog(true); s_dlg.reset_mode = GRESET_HARD; }
    else if (!strcmp(name, "checkout")) s_dlg.checkout_open = true;
    else if (!strcmp(name, "delete-tag")) { snprintf(s_dlg.op.name, sizeof(s_dlg.op.name), "v1.0"); s_dlg.delete_tag_open = true; }
}
