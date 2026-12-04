// Commit message box at the bottom of the Changes sidebar: summary (with the 50 / 72 counter), description,
// co-authors, "Amend last commit", and the commit button. Ctrl+Enter commits (CMD_COMMIT). The commit is one write
// task: prepare the index from the selection (every changed file) + git commit (changes_logic.h).
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/conflicts_logic.h"
#include "app/modal.h"
#include "app/views.h"
#include "app/widgets.h"
#include "git/log.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CommitMsg s_msg;
static CommitMsg s_before_amend;        // the box before "Amend last commit" filled in HEAD's message
static char s_coauthors[2048];
static bool s_show_coauthors, s_amend;
static u32 s_task;                      // commit task in flight
static u32 s_amend_seq;                 // HEAD message load (latest request)
static char s_last_sha[72], s_last_summary[256], s_last_repo[1024];

bool commit_box_busy() { return s_task != 0; }
const char* commit_last_sha() { return repo_path() && !strcmp(repo_path(), s_last_repo) ? s_last_sha : ""; }
const char* commit_last_summary() { return s_last_summary; }
void commit_forget_last() { s_last_sha[0] = 0; }

void commit_box_dev(bool coauthors, const char* summary) {
    if (coauthors) {
        s_show_coauthors = true;
        snprintf(s_coauthors, sizeof(s_coauthors), "Ada Lovelace <ada@example.com>");
    }
    if (summary) snprintf(s_msg.summary, sizeof(s_msg.summary), "%s", summary);
}

void commit_box_set_message(const char* message) {
    chg_message_split(message, s_msg.summary, sizeof(s_msg.summary), s_msg.description, sizeof(s_msg.description));
    g_app.focus_summary = true;
}

// ---- layout ---------------------------------------------------------------------------------------------------

// Dense: summary (1 line), description (3 lines, growing to 8 while focused or when the text is longer), the
// co-authors / amend toggles on one row, a slim full-width commit button.
static bool s_desc_active;              // the description had the focus last frame (its height follows)
static f32 pad() { return theme_section_pad(); }
static f32 pad_y() { return ui_px(6); }
static f32 gap() { return ui_px(4); }
static f32 desc_h() {
    u32 lines = 1;
    for (const char* p = s_msg.description; *p; ++p) lines += *p == '\n';
    u32 rows = s_desc_active ? (lines + 1 > 6 ? lines + 1 : 6) : lines;
    rows = rows < 3 ? 3 : rows > 8 ? 8 : rows;
    return floorf(ImGui::GetTextLineHeight() * (f32)rows + ImGui::GetStyle().FramePadding.y * 2.0f);
}
static f32 coauthors_h() { return floorf(ImGui::GetTextLineHeight() * 2.0f + ImGui::GetStyle().FramePadding.y * 2.0f); }
static f32 button_h() { return floorf(ImGui::GetFrameHeight() + ui_px(2)); }

static bool amend_pushed(const RepoSnap* s) {
    const char* head = git_status_str(&s->status, s->status.branch_oid);
    return s->has_upstream && head[0] && !git_str_list_contains(&s->unpushed, head);
}

f32 commit_box_height() {
    const RepoSnap* s = repo_snap();
    if (conflicts_resolving()) return 0.0f;
    f32 h = pad_y() * 2.0f + ImGui::GetFrameHeight() + gap() + desc_h() + gap() + ImGui::GetFrameHeight() + gap() + button_h();
    if (s_show_coauthors) h += gap() + coauthors_h();
    if (s_amend && s && amend_pushed(s)) h += ImGui::GetTextLineHeight() + gap();
    return h;
}

// Why committing is not possible right now ("" = it is).
static const char* blocked_reason(const RepoSnap* s, u32 files) {
    if (!s) return "Loading...";
    if (s_task) return "A commit is running.";
    if (s->status.conflicted) return "Resolve the conflicts first.";
    if (s->state.op == GIT_OP_MERGE) return "A merge is in progress: finish it with \"Continue merge\" or abort it.";
    if (s->state.op != GIT_OP_NONE) return "Continue or abort the operation in progress first.";
    if (!files && !s_amend) return "Select the files (or lines) to commit.";
    if (!s_msg.summary[0]) return "Enter a summary.";
    return "";
}

// ---- amend -------------------------------------------------------------------------------------------------------

namespace {
struct CommitHeadMsgReq {
    u32 seq;
    char repo[1024];
    Vec<char> msg;
};
}  // namespace

static void head_msg_work(TaskCtx* t) {
    CommitHeadMsgReq* r = (CommitHeadMsgReq*)t->user;
    t->ok = chg_head_message(r->repo, &r->msg, &t->err);
}

static void head_msg_done(TaskCtx* t) {
    CommitHeadMsgReq* r = (CommitHeadMsgReq*)t->user;
    if (t->ok && r->seq == s_amend_seq && s_amend && r->msg.data) commit_box_set_message(r->msg.data);
    else if (!t->ok) changes_task_error("Could not read the last commit", t, "git log -1");
    vec_free(&r->msg);
    free(r);
}

static void set_amend(bool on) {
    if (on == s_amend) return;
    s_amend = on;
    if (!on) {
        s_msg = s_before_amend;
        return;
    }
    s_before_amend = s_msg;
    CommitHeadMsgReq* r = (CommitHeadMsgReq*)calloc(1, sizeof(CommitHeadMsgReq));
    if (!r || !repo_path()) { free(r); return; }
    r->seq = ++s_amend_seq;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    const TaskDesc d = { "Reading the last commit", r->repo, TASK_READ, head_msg_work, head_msg_done, r };
    if (!task_start(&d)) free(r);
}

// ---- commit task ---------------------------------------------------------------------------------------------

namespace {
struct CommitTaskReq {
    ChgCommitReq* req;
    ChgCommitResult res;
    char summary[256];
};
}  // namespace

static void commit_work(TaskCtx* t) {
    CommitTaskReq* r = (CommitTaskReq*)t->user;
    t->ok = chg_commit_run(r->req, &r->res, &t->err);
}

static void commit_done(TaskCtx* t) {
    CommitTaskReq* r = (CommitTaskReq*)t->user;
    s_task = 0;
    if (t->ok) {
        snprintf(s_last_sha, sizeof(s_last_sha), "%s", r->res.sha);
        snprintf(s_last_summary, sizeof(s_last_summary), "%s", r->summary);
        snprintf(s_last_repo, sizeof(s_last_repo), "%s", r->req->repo);
        s_msg = {};
        s_before_amend = {};
        s_coauthors[0] = 0;
        s_show_coauthors = false;
        s_amend = false;
        changes_after_commit();
    } else if (!task_was_cancelled(t)) {
        if (r->res.identity_missing) {
            identity_prompt_open(true);
        } else if (r->res.stale) {
            ui_error_show("The selection changed", t->err.msg, nullptr);
            changes_reload_partial();
        } else {
            changes_task_error(r->req->amend ? "Amending the commit failed" : "Commit failed", t, "git commit");
        }
    }
    chg_commit_req_free(r->req);
    free(r);
}

void cmd_commit() {
    if (g_app.tab != TAB_CHANGES) return;
    changes_sync();
    const RepoSnap* s = repo_snap();
    ChgSet* set = changes_set();
    if (!s || !set || blocked_reason(s, chg_included_count(set))[0]) return;
    char bad[256];
    if (s_show_coauthors && chg_coauthors_check(s_coauthors, bad, sizeof(bad)) && bad[0]) {
        char msg[400];
        snprintf(msg, sizeof(msg), "\"%s\" is not a co-author. Write one per line as: Name <email@example.com>", bad);
        ui_error_show("Check the co-authors", msg, nullptr);
        return;
    }
    if (s_show_coauthors && !chg_coauthors_check(s_coauthors, nullptr, 0) && s_coauthors[0]) {
        ui_error_show("Check the co-authors", "Write one co-author per line as: Name <email@example.com>", nullptr);
        return;
    }
    CommitTaskReq* r = (CommitTaskReq*)calloc(1, sizeof(CommitTaskReq));
    if (!r) return;
    r->req = chg_commit_req(set, repo_path(), s_msg.summary, s_msg.description, s_show_coauthors ? s_coauthors : "", s_amend);
    snprintf(r->summary, sizeof(r->summary), "%s", s_msg.summary);
    if (!r->req) { free(r); return; }
    const TaskDesc d = { s_amend ? "Amending the last commit" : "Committing", repo_path(), TASK_WRITE, commit_work, commit_done, r };
    s_task = task_start(&d);
    if (!s_task) {
        chg_commit_req_free(r->req);
        free(r);
    }
}

void commit_retry() { cmd_commit(); }

// ---- squash message ------------------------------------------------------------------------------------------------

namespace {
struct CommitSquashMsgReq {
    char repo[1024];
    char path[1100];
    char msg[16384];
};
}  // namespace

static void squash_msg_work(TaskCtx* t) {
    CommitSquashMsgReq* r = (CommitSquashMsgReq*)t->user;
    Vec<char> text = {};
    t->ok = git_read_file(r->path, 256 * 1024, &text) && text.count;
    if (t->ok) conflict_merge_message(text.data, r->msg, sizeof(r->msg));     // '#' lines and trailing blanks dropped
    vec_free(&text);
}

static void squash_msg_done(TaskCtx* t) {
    CommitSquashMsgReq* r = (CommitSquashMsgReq*)t->user;
    const bool here = repo_path() && !strcmp(repo_path(), r->repo);
    if (t->ok && here && !s_amend && !s_msg.summary[0] && !s_msg.description[0] && r->msg[0]) commit_box_set_message(r->msg);
    free(r);
}

void commit_box_prefill_squash() {
    const GitRepoInfo* info = repo_info();
    if (!info || !repo_path()) return;
    CommitSquashMsgReq* r = (CommitSquashMsgReq*)calloc(1, sizeof(CommitSquashMsgReq));
    if (!r) return;
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    snprintf(r->path, sizeof(r->path), "%s/SQUASH_MSG", git_repo_str(info, info->git_dir));
    const TaskDesc d = { "Reading the squash message", r->repo, TASK_READ, squash_msg_work, squash_msg_done, r };
    if (!task_start(&d)) free(r);
}

void commit_box_amend() {
    const RepoSnap* s = repo_snap();
    if (!s || s->status.initial || s->state.op != GIT_OP_NONE || s_task) return;
    g_app.tab = TAB_CHANGES;
    if (s_amend) {
        g_app.focus_summary = true;
        return;
    }
    set_amend(true);
}

// ---- drawing ------------------------------------------------------------------------------------------------------

void commit_box() {
    if (conflicts_resolving()) return;
    changes_sync();
    const RepoSnap* s = repo_snap();
    static char box_repo[1024];
    if (strcmp(box_repo, repo_path() ? repo_path() : "") != 0) {     // another repository: no amend carried over
        snprintf(box_repo, sizeof(box_repo), "%s", repo_path() ? repo_path() : "");
        if (s_amend) set_amend(false);
    }
    ChgSet* set = changes_set();
    const u32 files = set ? chg_included_count(set) : 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, x = a.x + pad(), iw = w - pad() * 2.0f;
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::PushID("##commitbox");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap(), gap()));

    // Summary (as wide as the description; the 50 / 72 counter sits inside its frame).
    ImGui::SetCursorScreenPos(ImVec2(x, a.y + pad_y()));
    if (g_app.focus_summary) {
        ImGui::SetKeyboardFocusHere();
        g_app.focus_summary = false;
    }
    ui_summary_input("##summary", s_amend ? "Summary of the amended commit" : "Summary (required)", s_msg.summary, sizeof(s_msg.summary), iw);
    f32 y = ImGui::GetItemRectMax().y + gap();

    // Description.
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::InputTextMultiline("##description", s_msg.description, sizeof(s_msg.description), ImVec2(iw, desc_h()),
                              ImGuiInputTextFlags_WordWrap);
    s_desc_active = ImGui::IsItemActive();
    if (!s_msg.description[0] && !ImGui::IsItemActive()) {
        const ImVec2 fp = ImGui::GetStyle().FramePadding, dmin = ImGui::GetItemRectMin();
        dl->AddText(ImVec2(dmin.x + fp.x, dmin.y + fp.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), "Description");
    }
    y = ImGui::GetItemRectMax().y + gap();

    // Co-authors (one "Name <email>" per line).
    if (s_show_coauthors) {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::InputTextMultiline("##coauthors", s_coauthors, sizeof(s_coauthors), ImVec2(iw, coauthors_h()));
        if (!s_coauthors[0] && !ImGui::IsItemActive()) {
            const ImVec2 fp = ImGui::GetStyle().FramePadding, dmin = ImGui::GetItemRectMin();
            dl->AddText(ImVec2(dmin.x + fp.x, dmin.y + fp.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), "Co-author Name <email@example.com>");
        }
        y = ImGui::GetItemRectMax().y + gap();
    }

    // Toggles: co-authors, amend.
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    bool co = s_show_coauthors;
    if (theme_tool_toggle("Co-authors", &co)) s_show_coauthors = co;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) theme_tooltip("Add Co-authored-by trailers to the commit message");
    ImGui::SameLine();
    const bool can_amend = s && !s->status.initial && s->state.op == GIT_OP_NONE && !s_task;
    bool am = s_amend;
    if (!can_amend) ImGui::BeginDisabled();
    if (theme_tool_toggle("Amend last commit", &am)) set_amend(am);
    if (!can_amend) ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
        theme_tooltip(can_amend ? "Replace the last commit with this message and the selected changes" : "There is no commit to amend here");
    y = ImGui::GetItemRectMax().y;
    if (s_amend && s && amend_pushed(s)) {
        ui_text_ellipsis(dl, ImVec2(x, y + gap()), iw, "Already pushed: amending needs a force push.", ui_col(g_pal.warn));
        y += ImGui::GetTextLineHeight() + gap();
    }

    // Commit button.
    char label[400], esc[300];
    const char* branch = s ? repo_branch_name(s) : "";
    branch = branch[0] ? ui_label_esc(branch, esc, sizeof(esc)) : "HEAD";
    if (s_task) snprintf(label, sizeof(label), s_amend ? "Amending..." : "Committing...");
    else if (s_amend) snprintf(label, sizeof(label), "Amend last commit on %s", branch);
    else if (files) snprintf(label, sizeof(label), "Commit %u file%s to %s", files, files == 1 ? "" : "s", branch);
    else snprintf(label, sizeof(label), "Commit to %s", branch);
    const char* why = blocked_reason(s, files);
    const bool enabled = !why[0];
    ImGui::SetCursorScreenPos(ImVec2(x, y + gap()));
    if (!enabled) ImGui::BeginDisabled();
    ImGui::PushFont(g_fonts.medium, 0.0f);
    theme_primary_push();
    const bool pressed = ImGui::Button(label, ImVec2(iw, button_h()));
    theme_primary_pop();
    ImGui::PopFont();
    if (!enabled) {
        ImGui::EndDisabled();
        if (!s_task && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) theme_tooltip("%s", why);
    } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        theme_tooltip("Ctrl+Enter");
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    if (pressed && enabled) cmd_commit();
}
