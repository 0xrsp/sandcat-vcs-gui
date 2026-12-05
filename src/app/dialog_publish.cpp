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
static UiRepoBind s_repo;               // the repository being published
static GhlPublishReq s_form;
static u32 s_owner;                     // 0 = the user, else s_orgs.logins[s_owner - 1]
static GhOrgList s_orgs;
static bool s_orgs_loaded, s_orgs_loading;
static u32 s_task;

namespace {
struct PublishOrgsReq {
    char host[256];
    GhOrgList orgs;
};
struct PublishTask {
    GhlPublishReq req;
    GhRepoInfo created;
    GitOpResult res;
};
}  // namespace

// github.com, or an Enterprise host gh is signed in to (the host selector only shows with more than one).
static char s_host[256] = "github.com";
static char s_orgs_host[256];           // host of s_orgs / the load in flight

static const char* login() {
    const GhAuthStatus* a = repo_gh_auth();
    const GhAccount* acc = a ? gh_auth_active(a, s_host) : nullptr;
    return acc ? gh_auth_str(a, acc->login) : nullptr;
}

static void orgs_work(TaskCtx* t) {
    PublishOrgsReq* r = (PublishOrgsReq*)t->user;
    t->ok = gh_orgs_list(r->host, &t->cancel, &r->orgs, &t->err);
}

static void orgs_done(TaskCtx* t) {
    PublishOrgsReq* r = (PublishOrgsReq*)t->user;
    s_orgs_loading = false;
    if (t->ok && !_stricmp(r->host, s_host)) {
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
    ui_repo_bind(&s_repo);
    s_open = true;
}

// The signed-in user's organizations on s_host, once per host.
static void orgs_poll() {
    if (s_orgs_loading || !g_gh.ok || !login()) return;
    if (s_orgs_loaded && !_stricmp(s_orgs_host, s_host)) return;
    PublishOrgsReq* r = (PublishOrgsReq*)calloc(1, sizeof(PublishOrgsReq));
    if (!r) return;
    snprintf(r->host, sizeof(r->host), "%s", s_host);
    snprintf(s_orgs_host, sizeof(s_orgs_host), "%s", s_host);
    gh_org_list_free(&s_orgs);
    s_orgs_loaded = false;
    s_owner = 0;
    const TaskDesc d = { "Loading your organizations", "", TASK_READ, orgs_work, orgs_done, r };
    if (task_start(&d)) s_orgs_loading = true;
    else free(r);
}

void publish_dialog_host(const char* host) {
    char h[256];
    snprintf(h, sizeof(h), "%s", host && host[0] ? host : "github.com");
    snprintf(s_host, sizeof(s_host), "%s", h);
    s_owner = 0;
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
    ui_repo_keep(&s_repo, &s_open);
    if (!ui_modal_begin("##publish", "Publish repository", &s_open, ui_px(500))) return;
    const RepoSnap* s = repo_snap();
    const bool running = s_task != 0;
    // Enterprise accounts: where to create it (only drawn with more than one host).
    if (g_gh.ok && repo_gh_auth()) {
        if (running) ImGui::BeginDisabled();
        const f32 y0 = ImGui::GetCursorPosY();
        if (github_host_combo("##publish_host", "GitHub host", s_host, sizeof(s_host))) s_owner = 0;
        if (ImGui::GetCursorPosY() > y0 + 1.0f) ui_form_gap();
        if (running) ImGui::EndDisabled();
    }
    orgs_poll();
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
        char text[400], button[300];
        snprintf(text, sizeof(text), "Sign in to %s with the GitHub CLI to publish this repository.", s_host);
        snprintf(button, sizeof(button), "Sign in to %s", s_host);
        ui_form_note(BANNER_INFO, text);
        ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
        if (ImGui::Button(button)) github_sign_in_open(s_host);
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
    ImGui::SetNextItemWidth(ui_px(240));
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
        ImGui::Dummy(ImVec2(0.0f, ui_px(3)));
        TaskInfo info = {};
        task_info(s_task, &info);
        if (ui_progress_button("##pub_progress", "Publishing", ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight() + ui_px(2)), true,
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
            snprintf(p->req.host, sizeof(p->req.host), "%s", s_host);
            snprintf(p->req.name, sizeof(p->req.name), "%s", clean);
            if (s_owner && s_owner <= s_orgs.logins.count) snprintf(p->req.org, sizeof(p->req.org), "%s", gh_org_str(&s_orgs, s_orgs.logins.data[s_owner - 1]));
            p->req.replace_origin = s_replace_origin;
            snprintf(p->req.branch, sizeof(p->req.branch), "%s", s->status.initial ? "" : repo_branch_name(s));
            char url[600];
            snprintf(url, sizeof(url), "https://%s/x/y.git", s_host);
            tbui_net_for_url(url, &p->req.net);
            const TaskDesc d = { "Publishing to GitHub", repo_path(), TASK_WRITE, publish_work, publish_done, p };
            s_task = task_start(&d);
            if (!s_task) free(p);
        }
    }
    ui_modal_end();
}
