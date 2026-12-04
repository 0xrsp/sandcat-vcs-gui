// Publish repository: creates the repository on GitHub (your account or one of your organizations; name,
// description, private), points "origin" at it and pushes the current branch with --set-upstream.
#include "app/app.h"
#include "app/github_logic.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/widgets.h"
#include "gh/gh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool s_open, s_replace_origin;
static GhlPublishReq s_form;
static u32 s_owner;                     // 0 = the user, else s_orgs.logins[s_owner - 1]
static GhOrgList s_orgs;
static bool s_orgs_loaded, s_orgs_loading;
static u32 s_task;

namespace {
struct PublishOrgsReq {
    GhOrgList orgs;
};
struct PublishTask {
    GhlPublishReq req;
    GhRepoInfo created;
    GitOpResult res;
};
}  // namespace

static const char* HOST = "github.com";

static const char* login() {
    const GhAuthStatus* a = repo_gh_auth();
    const GhAccount* acc = a ? gh_auth_active(a, HOST) : nullptr;
    return acc ? gh_auth_str(a, acc->login) : nullptr;
}

static void orgs_work(TaskCtx* t) {
    PublishOrgsReq* r = (PublishOrgsReq*)t->user;
    t->ok = gh_orgs_list(HOST, &t->cancel, &r->orgs, &t->err);
}

static void orgs_done(TaskCtx* t) {
    PublishOrgsReq* r = (PublishOrgsReq*)t->user;
    s_orgs_loading = false;
    if (t->ok) {
        gh_org_list_free(&s_orgs);
        s_orgs = r->orgs;
        r->orgs = {};
        s_orgs_loaded = true;
    }
    gh_org_list_free(&r->orgs);
    free(r);
}

void publish_dialog_open() {
    const RepoSnap* s = repo_snap();
    const char* path = repo_path();
    if (!s || !path) return;
    s_form = {};
    char leaf[256];
    tb_path_leaf(path, leaf, sizeof(leaf));
    ghl_repo_name_sanitize(app_repo_name() ? app_repo_name() : leaf, s_form.name, sizeof(s_form.name));
    s_form.is_private = true;
    s_owner = 0;
    s_replace_origin = false;
    s_open = true;
    if (!s_orgs_loaded && !s_orgs_loading && g_gh.ok && login()) {
        PublishOrgsReq* r = (PublishOrgsReq*)calloc(1, sizeof(PublishOrgsReq));
        const TaskDesc d = { "Loading your organizations", "", TASK_READ, orgs_work, orgs_done, r };
        if (r && task_start(&d)) s_orgs_loading = true;
        else free(r);
    }
}

static void publish_work(TaskCtx* t) {
    PublishTask* p = (PublishTask*)t->user;
    t->ok = ghl_publish(&p->req, &t->cancel, task_progress_fn, t, &p->created, &p->res, &t->err);
}

static void publish_done(TaskCtx* t) {
    PublishTask* p = (PublishTask*)t->user;
    if (s_task == t->id) s_task = 0;
    if (t->ok) {
        s_open = false;
        repo_refresh_github();
        toolbar_repo_meta_reload();
    } else if (!task_was_cancelled(t)) {
        char url[600];
        snprintf(url, sizeof(url), "https://%s/", p->req.host);
        // After the GitHub repository exists, failures are git's (remote / push): say what is left to do.
        const bool created = p->created.repo.clone_url[0] != 0;
        tbui_show_failure(created ? "The repository was created on GitHub, but pushing failed" : "Publishing failed", p->res.fail, t->err.msg, url,
                          created ? "git push --set-upstream origin" : nullptr);
    }
    free(p);
}

void publish_dialog_draw() {
    if (!ui_modal_begin("##publish", "Publish repository", &s_open, ui_px(560))) return;
    const RepoSnap* s = repo_snap();
    const bool running = s_task != 0;
    const char* me = g_gh.ok ? login() : nullptr;
    bool note = true;
    if (!g_gh.ok) {
        ui_form_note(BANNER_WARN, "Publishing needs the GitHub CLI (gh). Install it from cli.github.com, then sign in.");
        if (ImGui::Button("Download GitHub CLI")) app_open_url("https://cli.github.com/");
    } else if (!repo_gh_auth()) {
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Checking your GitHub sign-in...");
    } else if (!me) {
        ui_form_note(BANNER_INFO, "Sign in to GitHub with the GitHub CLI to publish this repository.");
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        if (ImGui::Button("Sign in to GitHub.com")) github_sign_in_open(HOST);
    } else {
        note = false;
    }
    if (running) ImGui::BeginDisabled();
    if (note) ui_form_gap();
    ui_form_label("Name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##name", s_form.name, sizeof(s_form.name));
    char clean[128];
    ghl_repo_name_sanitize(s_form.name, clean, sizeof(clean));
    if (s_form.name[0] && strcmp(clean, s_form.name)) {
        char line[300];
        snprintf(line, sizeof(line), "Will be created as %s", clean[0] ? clean : "(nothing left: choose another name)");
        ui_form_note(BANNER_WARN, line);
    }
    ui_form_gap();
    ui_form_label("Description");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##desc", "Optional", s_form.description, sizeof(s_form.description));
    ui_form_gap();
    ui_form_label("Owner");
    ImGui::SetNextItemWidth(ui_px(280));
    const char* owner_name = s_owner == 0 || s_owner > s_orgs.logins.count ? (me ? me : "(not signed in)") : gh_org_str(&s_orgs, s_orgs.logins.data[s_owner - 1]);
    if (ImGui::BeginCombo("##owner", owner_name)) {
        if (ImGui::Selectable(me ? me : "(not signed in)", s_owner == 0)) s_owner = 0;
        for (u32 i = 0; i < s_orgs.logins.count; ++i)
            if (ImGui::Selectable(gh_org_str(&s_orgs, s_orgs.logins.data[i]), s_owner == i + 1)) s_owner = i + 1;
        ImGui::EndCombo();
    }
    if (s_orgs_loading) {
        ImGui::SameLine();
        ui_spinner(ImGui::GetTextLineHeight());
    }
    ui_form_gap();
    ImGui::Checkbox("Keep this code private", &s_form.is_private);
    const char* origin = s ? repo_remote_url(s, "origin") : "";
    if (origin[0]) {
        ui_form_gap();
        char line[1400];
        snprintf(line, sizeof(line), "This repository already has a remote named \"origin\" (%s).", origin);
        ui_form_note(BANNER_WARN, line);
        ImGui::Checkbox("Point \"origin\" at the new GitHub repository", &s_replace_origin);
    }
    if (s && s->status.initial) {
        ui_form_gap();
        ui_form_hint("There is no commit yet: the empty repository is created and set as \"origin\"; publish the branch after your first commit.");
    }
    if (running) ImGui::EndDisabled();
    if (running) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(6)));
        TaskInfo info = {};
        task_info(s_task, &info);
        if (ui_progress_button("##pub_progress", "Publishing", ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight() + ui_px(6)), true,
                               info.fraction, info.text[0] ? info.text : info.label) == PROGBTN_CANCEL)
            task_cancel(s_task);
    }
    const bool can = !running && s && me && clean[0] && (!origin[0] || s_replace_origin);
    static const char* const buttons[] = { "Cancel", "Publish repository" };
    const i32 b = ui_modal_buttons(buttons, 2, 1, 0, can, false, 1u << 1);
    if (b == 1 && can) {
        PublishTask* p = (PublishTask*)calloc(1, sizeof(PublishTask));
        if (p) {
            p->req = s_form;
            snprintf(p->req.repo, sizeof(p->req.repo), "%s", repo_path());
            snprintf(p->req.host, sizeof(p->req.host), "%s", HOST);
            snprintf(p->req.name, sizeof(p->req.name), "%s", clean);
            if (s_owner && s_owner <= s_orgs.logins.count) snprintf(p->req.org, sizeof(p->req.org), "%s", gh_org_str(&s_orgs, s_orgs.logins.data[s_owner - 1]));
            p->req.replace_origin = s_replace_origin;
            snprintf(p->req.branch, sizeof(p->req.branch), "%s", s->status.initial ? "" : repo_branch_name(s));
            char url[600];
            snprintf(url, sizeof(url), "https://%s/x/y.git", HOST);
            tbui_net_for_url(url, &p->req.net);
            const TaskDesc d = { "Publishing to GitHub", repo_path(), TASK_WRITE, publish_work, publish_done, p };
            s_task = task_start(&d);
            if (!s_task) free(p);
        }
    }
    ui_modal_end();
}
