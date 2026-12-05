// GitHub in the toolbar and banners: CI checks of the pushed HEAD (polled while pending and the window is active) with
// a popover list, the branch's open pull request, create / view pull request, view on GitHub, the gh banners (missing,
// not signed in, fork without upstream, fork behaviour) and the sign-in flow (gh auth login in its own console).
#include "app/app.h"
#include "app/chrome.h"
#include "app/github_logic.h"
#include "app/icons.h"
#include "app/modal.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include "core/timer.h"
#include "gh/gh.h"
#include "gh/pulls.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const f64 CHECKS_POLL_S = 45.0;

// The GitHub repository of the current one when gh can talk to it (signed in on its host), else null.
static const RepoGitHub* gh_repo_ready() {
    const RepoGitHub* gh = repo_github();
    const GhAuthStatus* auth = repo_gh_auth();
    if (!g_gh.ok || !gh->parsed || !gh->is_github || !auth || !gh_auth_active(auth, gh->url.host)) return nullptr;
    return gh;
}

// ---- checks -------------------------------------------------------------------------------------------------------------

namespace {
struct ChecksReq {
    u32 token;
    char host[256], owner[128], name[128], sha[72];
    GhChecks checks;
};
struct PullReq {
    u32 token;
    char host[256], owner[128], name[128], head_owner[128], branch[256];
    GhPull pull;
};
}  // namespace

static GhChecks s_checks;
static char s_checks_key[700];          // host/owner/name@sha of s_checks (or of the load in flight)
static bool s_checks_have, s_checks_loading;
static f64 s_checks_time;
static u32 s_checks_token;
static char s_checks_error[256];
static bool s_checks_force;             // F5: load the checks again even when finished (the old ones stay shown)

static GhPull s_pull;
static char s_pull_key[1000];
static bool s_pull_loading;
static u32 s_pull_token;

void github_refresh() {
    s_checks_force = true;
    s_pull_key[0] = 0;
}

static void checks_work(TaskCtx* t) {
    ChecksReq* r = (ChecksReq*)t->user;
    t->ok = gh_checks_get(r->host, r->owner, r->name, r->sha, &t->cancel, &r->checks, &t->err);
}

static void checks_done(TaskCtx* t) {
    ChecksReq* r = (ChecksReq*)t->user;
    if (r->token == s_checks_token) {
        s_checks_loading = false;
        s_checks_time = timer_now();
        if (t->ok) {
            gh_checks_free(&s_checks);
            s_checks = r->checks;
            r->checks = {};
            s_checks_have = true;
            s_checks_error[0] = 0;
        } else if (!task_was_cancelled(t)) {
            snprintf(s_checks_error, sizeof(s_checks_error), "%s", t->err.msg);
            s_checks_have = true;       // don't hammer: polled again like a pending result
        }
    }
    gh_checks_free(&r->checks);
    free(r);
}

static void pull_work(TaskCtx* t) {
    PullReq* r = (PullReq*)t->user;
    t->ok = gh_pull_for_branch(r->host, r->owner, r->name, r->head_owner, r->branch, &t->cancel, &r->pull, &t->err);
}

static void pull_done(TaskCtx* t) {
    PullReq* r = (PullReq*)t->user;
    if (r->token == s_pull_token) {
        s_pull_loading = false;
        s_pull = t->ok ? r->pull : GhPull{};
    }
    free(r);
}

// Starts / schedules the checks and pull request loads for the current state; returns whether HEAD is pushed.
static bool github_poll(const RepoSnap* s, const RepoGitHub* gh) {
    if (!s || !gh || s->status.detached || s->status.initial || !s->status.upstream || !s->status.has_ab) return false;
    // Pull request of the branch (base per fork behaviour), reloaded when the branch or its remote sha changes.
    GhlPrTarget t;
    const char* rbranch = repo_upstream_branch(s);
    if (rbranch[0] && ghl_pr_target(&gh->url, gh->has_info ? &gh->info : nullptr, gh->fork_behavior, &t)) {
        char key[1000];
        snprintf(key, sizeof(key), "%s/%s/%s:%s:%s@%s", t.host, t.base_owner, t.name, t.head_owner, rbranch, repo_upstream_sha(s));
        if (strcmp(key, s_pull_key) && !s_pull_loading) {
            snprintf(s_pull_key, sizeof(s_pull_key), "%s", key);
            PullReq* r = (PullReq*)calloc(1, sizeof(PullReq));
            if (r) {
                r->token = ++s_pull_token;
                snprintf(r->host, sizeof(r->host), "%s", t.host);
                snprintf(r->owner, sizeof(r->owner), "%s", t.base_owner);
                snprintf(r->name, sizeof(r->name), "%s", t.name);
                snprintf(r->head_owner, sizeof(r->head_owner), "%s", t.head_owner);
                snprintf(r->branch, sizeof(r->branch), "%s", rbranch);
                const TaskDesc d = { "Looking for a pull request", "", TASK_READ, pull_work, pull_done, r };
                if (task_start(&d)) s_pull_loading = true;
                else free(r);
            }
        }
    }
    if (s->status.ahead) return false;      // HEAD itself isn't on GitHub yet
    const char* sha = git_status_str(&s->status, s->status.branch_oid);
    char key[700];
    snprintf(key, sizeof(key), "%s/%s/%s@%s", gh->url.host, gh->url.owner, gh->url.name, sha);
    const bool same = !strcmp(key, s_checks_key);
    const bool forced = s_checks_force && !s_checks_loading;
    if (forced || ghl_checks_due(same && s_checks_have, s_checks.aggregate, s_checks_loading, repo_window_active(), timer_now(), s_checks_time, CHECKS_POLL_S)) {
        s_checks_force = false;
        if (!same) {
            gh_checks_free(&s_checks);
            s_checks_have = false;
            s_checks_error[0] = 0;
        }
        snprintf(s_checks_key, sizeof(s_checks_key), "%s", key);
        ChecksReq* r = (ChecksReq*)calloc(1, sizeof(ChecksReq));
        if (r) {
            r->token = ++s_checks_token;
            snprintf(r->host, sizeof(r->host), "%s", gh->url.host);
            snprintf(r->owner, sizeof(r->owner), "%s", gh->url.owner);
            snprintf(r->name, sizeof(r->name), "%s", gh->url.name);
            snprintf(r->sha, sizeof(r->sha), "%s", sha);
            const TaskDesc d = { "Loading checks", "", TASK_READ, checks_work, checks_done, r };
            if (task_start(&d)) s_checks_loading = true;
            else free(r);
        }
    } else if (same && s_checks_have && (s_checks.aggregate == GH_OUT_PENDING || s_checks_error[0])) {
        repo_wake_at(s_checks_time + CHECKS_POLL_S + 0.5);
    }
    return same;
}

static ImVec4 outcome_color(u8 o) {
    switch (o) {
        case GH_OUT_SUCCESS: return g_pal.ok;
        case GH_OUT_FAILURE: return g_pal.error;
        case GH_OUT_PENDING: return g_pal.warn;
        default: return g_pal.on_surface_variant;
    }
}

static u8 outcome_icon(u8 o) {
    switch (o) {
        case GH_OUT_SUCCESS: return ICON_CHECK;
        case GH_OUT_FAILURE: return ICON_X;
        case GH_OUT_PENDING: return ICON_DOT;
        default: return ICON_CI;
    }
}

static bool s_dev_checks_popup;

// The host of an http(s) URL ("ci.example.com"); false for anything else (no link then).
static bool check_url_host(const char* url, char* host, u32 cap) {
    host[0] = 0;
    const char* p = nullptr;
    if (!_strnicmp(url, "https://", 8)) p = url + 8;
    else if (!_strnicmp(url, "http://", 7)) p = url + 7;
    if (!p) return false;
    const char* at = nullptr;           // user:pass@host
    const char* e = p;
    while (*e && *e != '/' && *e != '?' && *e != '#') {
        if (*e == '@') at = e;
        ++e;
    }
    if (at) p = at + 1;
    const char* colon = (const char*)memchr(p, ':', (size_t)(e - p));
    if (colon) e = colon;
    if (e == p || (u32)(e - p) >= cap) return false;
    for (const char* c = p; c < e; ++c)
        if ((u8)*c <= ' ' || *c == '\\') return false;
    snprintf(host, cap, "%.*s", (int)(e - p), p);
    return true;
}

bool github_checks_popover(ImVec2 pos, const GhChecks* cs, const char* error, bool loading) {
    // One scrolling region: the summary + Refresh stay on top, only the list below scrolls; the popup itself never
    // does (its height is capped to a part of the window and the list gets what is left).
    const f32 max_h = floorf(ImGui::GetMainViewport()->WorkSize.y * 0.6f);
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(ui_px(460), 0.0f), ImVec2(ui_px(460), max_h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(12), ui_px(10)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(8), ui_px(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui_px(6));
    ImGui::PushStyleColor(ImGuiCol_Border, theme_is_dark() ? g_pal.outline : g_pal.outline_variant);
    const bool open = ImGui::BeginPopup("##checks_pop", ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    if (!open) return false;
    char sum[128];
    const f32 avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushFont(g_fonts.medium, 0.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(ghl_checks_summary(cs, sum, sizeof(sum)));
    ImGui::PopFont();
    ImGui::SameLine(avail - theme_tool_button_width("Refresh") + ImGui::GetStyle().WindowPadding.x);
    const bool refresh = theme_tool_button("Refresh") && !loading;
    if (error && error[0]) ui_form_note(BANNER_ERROR, error);
    ImGui::Separator();
    const f32 rh = floorf(ImGui::GetTextLineHeight() * 2.0f + ui_px(10));
    const i64 now = (i64)_time64(nullptr);
    const f32 used = ImGui::GetCursorPosY() + ImGui::GetStyle().WindowPadding.y;
    const f32 list_h = fmaxf(rh, fminf(rh * (f32)(cs->checks.count ? cs->checks.count : 1), max_h - used));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##checks_list", ImVec2(ImGui::GetContentRegionAvail().x, list_h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 w = ImGui::GetContentRegionAvail().x;     // less the list's scrollbar when it has one
    for (u32 i = 0; i < cs->checks.count; ++i) {
        const GhCheck& c = cs->checks.data[i];
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)i);
        // Details URLs come from the check's app (third-party sites): only http(s), and the tooltip names the host.
        const char* raw_url = gh_checks_str(cs, c.url);
        char host[256];
        const char* url = check_url_host(raw_url, host, sizeof(host)) ? raw_url : "";
        if (ImGui::InvisibleButton("##row", ImVec2(w, rh)) && url[0]) app_open_url(url);
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hov) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(g_pal.secondary_container), ui_px(4));
        const f32 is = ui_px(14), lh = ImGui::GetTextLineHeight();
        ui_icon(dl, outcome_icon(c.outcome), ImVec2(floorf(a.x + ui_px(8) + is * 0.5f), floorf(a.y + rh * 0.5f)), is, ui_col(outcome_color(c.outcome)));
        const f32 tx = a.x + ui_px(8) + is + ui_px(10);
        char dur[32], detail[300];
        ghl_check_duration(gh_checks_str(cs, c.started_at), gh_checks_str(cs, c.completed_at), now, dur, sizeof(dur));
        const char* desc = gh_checks_str(cs, c.description);
        snprintf(detail, sizeof(detail), "%s%s%s%s%s", ghl_check_state_text(&c), dur[0] ? " in " : "", dur, desc[0] ? "  \xC2\xB7  " : "", desc);
        const f32 y0 = floorf(a.y + (rh - lh * 2.0f) * 0.5f);
        ImGui::PushFont(g_fonts.medium, 0.0f);
        ui_text_ellipsis(dl, ImVec2(tx, y0), a.x + w - tx - ui_px(8), gh_checks_str(cs, c.name), ui_col(g_pal.on_surface));
        ImGui::PopFont();
        ui_text_ellipsis(dl, ImVec2(tx, y0 + lh), a.x + w - tx - ui_px(8), detail, ui_col(g_pal.on_surface_variant));
        if (hov && url[0]) theme_tooltip("Open the details on %s", host);
    }
    if (!cs->checks.count) ImGui::TextColored(g_pal.on_surface_variant, "%s", loading ? "Loading..." : "No checks ran on this commit.");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndPopup();
    return refresh;
}

static bool s_pushed;                   // HEAD is on GitHub (checks apply), from the last github_poll_frame

void github_poll_frame() { s_pushed = github_poll(repo_snap(), gh_repo_ready()); }

u64 github_pr_number() { return gh_repo_ready() && s_pull.found && s_pull_key[0] ? s_pull.number : 0; }

static f32 chip_width(const char* text) { return chrome_chip_width(text); }
static bool chip(const char* id, u8 icon, ImU32 icon_col, const char* text, ImU32 text_col, f32 h, bool open) {
    return chrome_chip(id, icon, icon_col, text, text_col, h, open);
}

f32 github_checks_chip(f32 h, bool measure) {
    const RepoGitHub* gh = gh_repo_ready();
    if (!gh || !s_pushed || (!s_checks_have && !s_checks_loading)) return 0.0f;
    if (s_checks_have && !s_checks.checks.count && !s_checks_error[0]) return 0.0f;    // nothing ran: no indicator
    char text[128];
    if (!s_checks_have) snprintf(text, sizeof(text), "Checks...");
    else if (s_checks_error[0] && !s_checks.checks.count) snprintf(text, sizeof(text), "Checks unavailable");
    else ghl_checks_summary(&s_checks, text, sizeof(text));
    if (measure) return chip_width(text);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const u8 agg = s_checks_have ? s_checks.aggregate : GH_OUT_PENDING;
    const bool open = ImGui::IsPopupOpen("##checks_pop");
    if (chip("##checks", ICON_CI, ui_col(outcome_color(agg)), text, ui_col(g_pal.on_surface_variant), h, open) || s_dev_checks_popup) {
        s_dev_checks_popup = false;
        ImGui::OpenPopup("##checks_pop");
    }
    const f32 w = chip_width(text);
    if (github_checks_popover(ImVec2(a.x + w, a.y + h + ui_px(4)), &s_checks, s_checks_error, s_checks_loading)) s_checks_key[0] = 0;
    return w;
}

// The gh account for the current repository's host (github.com when it isn't on GitHub).
static const char* account_host() {
    const RepoGitHub* gh = app_repo_path() && repo_state() == REPO_READY ? repo_github() : nullptr;
    return gh && gh->is_github ? gh->url.host : "github.com";
}

f32 github_account_chip(f32 h, bool measure) {
    char text[200];
    const GhAuthStatus* auth = g_gh.ok ? repo_gh_auth() : nullptr;
    const char* host = account_host();
    const GhAccount* acc = auth ? gh_auth_active(auth, host) : nullptr;
    ImVec4 col = g_pal.on_surface_variant;
    if (!g_gh.ok) {
        snprintf(text, sizeof(text), "gh missing");
        col = g_pal.warn;
    } else if (!auth) {
        snprintf(text, sizeof(text), "gh...");
    } else if (acc) {
        snprintf(text, sizeof(text), "%s", gh_auth_str(auth, acc->login));
    } else {
        snprintf(text, sizeof(text), "Sign in");
        col = g_pal.primary;
    }
    if (measure) return chip_width(text);
    if (chip("##account", ICONX_USER, ui_col(col), text, ui_col(acc ? g_pal.on_surface : col), h, false)) {
        if (!g_gh.ok) app_open_url("https://cli.github.com/");
        else if (auth && !acc) github_sign_in_open(host);
    }
    if (ImGui::IsItemHovered()) {
        if (!g_gh.ok) theme_tooltip("GitHub CLI (gh) was not found: GitHub features are off. Click to download it.");
        else if (acc) theme_tooltip("Signed in to %s as %s (GitHub CLI)", host, gh_auth_str(auth, acc->login));
        else if (auth) theme_tooltip("Not signed in to %s: click to sign in with the GitHub CLI", host);
    }
    return chip_width(text);
}

const char* github_status_text(char* buf, u32 cap, bool* attention) {
    *attention = false;
    if (!g_gh.ok) {
        *attention = true;
        snprintf(buf, cap, "gh missing");
        return buf;
    }
    const GhAuthStatus* auth = repo_gh_auth();
    const char* host = account_host();
    const GhAccount* acc = auth ? gh_auth_active(auth, host) : nullptr;
    if (!auth) snprintf(buf, cap, "gh %u.%u", g_gh.version[0], g_gh.version[1]);
    else if (acc) snprintf(buf, cap, "gh: %s@%s", gh_auth_str(auth, acc->login), host);
    else {
        snprintf(buf, cap, "gh: not signed in");
        *attention = true;
    }
    return buf;
}

// ---- sign-in ------------------------------------------------------------------------------------------------------------

namespace {
struct SignInReq {
    char host[256];
    GhAuthStatus status;
    char login[128];
    i32 ok;
};
}  // namespace

enum SignInStep : u8 { SIGNIN_INTRO, SIGNIN_RUNNING, SIGNIN_DONE };
static bool s_signin_open;
static u8 s_signin_step;
static char s_signin_host[256], s_signin_result[1100];
static bool s_signin_ok;
static u32 s_signin_task;

void github_sign_in_open(const char* host) {
    if (s_signin_task) {
        s_signin_open = true;
        return;
    }
    snprintf(s_signin_host, sizeof(s_signin_host), "%s", host && host[0] ? host : "github.com");
    s_signin_step = SIGNIN_INTRO;
    s_signin_open = true;
}

static void signin_work(TaskCtx* t) {
    SignInReq* r = (SignInReq*)t->user;
    t->ok = gh_auth_login(r->host, &t->cancel, &r->status, &t->err);
    const GhAccount* a = gh_auth_active(&r->status, r->host);
    if (a) snprintf(r->login, sizeof(r->login), "%s", gh_auth_str(&r->status, a->login));
}

static void signin_done(TaskCtx* t) {
    SignInReq* r = (SignInReq*)t->user;
    s_signin_task = 0;
    s_signin_step = SIGNIN_DONE;
    s_signin_ok = t->ok;
    if (task_was_cancelled(t)) snprintf(s_signin_result, sizeof(s_signin_result), "Sign-in was cancelled.");
    else if (t->ok) snprintf(s_signin_result, sizeof(s_signin_result), "You are signed in to %s as %s.", r->host, r->login[0] ? r->login : "(unknown)");
    else snprintf(s_signin_result, sizeof(s_signin_result), "The sign-in window closed, but %s has no working account yet:\n%s", r->host, t->err.msg);
    s_signin_open = true;
    repo_refresh_github();      // the app-wide login state
    gh_auth_free(&r->status);
    free(r);
}

static void signin_dialog() {
    char title[300];
    snprintf(title, sizeof(title), "Sign in to %s##signin", s_signin_host);
    if (!ui_modal_begin("##signin", title, &s_signin_open, ui_px(480))) return;
    ImGui::PushTextWrapPos(0.0f);
    if (s_signin_step == SIGNIN_INTRO) {
        ImGui::TextUnformatted("A console window opens and runs the GitHub CLI's sign-in:");
        ImGui::PushFont(g_fonts.mono, theme_mono_size());
        ImGui::TextColored(g_pal.on_surface_variant, "gh auth login --web --git-protocol https --hostname %s", s_signin_host);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ImGui::TextUnformatted("Copy the one-time code it shows, finish in your browser, and the window closes by itself.");
        ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
        ui_form_hint("gh may ask \"Authenticate Git with your GitHub credentials?\". Either answer works for this app (it hands git "
                     "gh's login on every push / pull); \"yes\" also sets up git in your global configuration to use gh.");
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel", "Open sign-in" };
        if (ui_modal_buttons(buttons, 2, 1, 0, true, false, 1u << 1) == 1) {
            SignInReq* r = (SignInReq*)calloc(1, sizeof(SignInReq));
            if (r) {
                snprintf(r->host, sizeof(r->host), "%s", s_signin_host);
                const TaskDesc d = { "Signing in to GitHub", "", TASK_READ, signin_work, signin_done, r };
                s_signin_task = task_start(&d);
                if (s_signin_task) s_signin_step = SIGNIN_RUNNING;
                else free(r);
            }
        }
    } else if (s_signin_step == SIGNIN_RUNNING) {
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Waiting for the sign-in window to close...");
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel sign-in" };
        if (ui_modal_buttons(buttons, 1, -1, 0) == 0 && s_signin_task) task_cancel(s_signin_task);
    } else {
        ui_form_note(s_signin_ok ? BANNER_SUCCESS : BANNER_ERROR, s_signin_result);
        ImGui::PopTextWrapPos();
        static const char* const ok_buttons[] = { "Close" };
        static const char* const retry_buttons[] = { "Close", "Try again" };
        if (s_signin_ok) ui_modal_buttons(ok_buttons, 1, 0, 0);
        else if (ui_modal_buttons(retry_buttons, 2, 1, 0, true, false, 1u << 1) == 1) s_signin_step = SIGNIN_INTRO;
    }
    ui_modal_end();
}

// ---- authentication failed ------------------------------------------------------------------------------------------------

static bool s_auth_open;
static char s_auth_host[256], s_auth_msg[1024];

void github_auth_failed(const char* host, const char* message) {
    snprintf(s_auth_host, sizeof(s_auth_host), "%s", host);
    snprintf(s_auth_msg, sizeof(s_auth_msg), "%s", message ? message : "");
    s_auth_open = true;
}

static void auth_dialog() {
    if (!ui_modal_begin("##auth_failed", "Authentication failed", &s_auth_open, ui_px(480))) return;
    const GhAuthStatus* auth = repo_gh_auth();
    const GhAccount* acc = auth ? gh_auth_active(auth, s_auth_host) : nullptr;
    ImGui::PushTextWrapPos(0.0f);
    if (acc)
        ImGui::Text("%s didn't accept the credentials of %s. The account may lack access to this repository, or its token expired: "
                    "sign in again to refresh it.", s_auth_host, gh_auth_str(auth, acc->login));
    else
        ImGui::Text("%s needs you to sign in. Sign in with the GitHub CLI and try again.", s_auth_host);
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ImGui::PushFont(g_fonts.mono, theme_mono_size());
    ImGui::PushStyleColor(ImGuiCol_Text, g_pal.on_surface_variant);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(s_auth_msg);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
    static const char* const buttons[] = { "Close", "Sign in" };
    if (ui_modal_buttons(buttons, 2, 1, 0, g_gh.ok) == 1) github_sign_in_open(s_auth_host);
    ui_modal_end();
}

// ---- forks ------------------------------------------------------------------------------------------------------------------

static bool s_fork_open;
static int s_fork_choice;
static char s_fork_repo[1024];
static UiRepoBind s_fork_bind;

namespace {
struct ForkReq {
    char repo[1024];
    u8 behavior;
    char upstream_url[2048];    // add upstream (fork banner) when set
    TbNet net;
};
}  // namespace

static void fork_work(TaskCtx* t) {
    ForkReq* r = (ForkReq*)t->user;
    if (r->upstream_url[0]) {
        GitRemoteAuth auth;
        GitNetOpts net;
        tb_net_opts(&r->net, &auth, &net, task_progress_fn, t, &t->cancel);
        t->ok = tb_fork_add_upstream(r->repo, r->upstream_url, true, &net, &t->err);
    } else {
        t->ok = tb_fork_behavior_set(r->repo, r->behavior, &t->err);
    }
}

static void fork_done(TaskCtx* t) {
    ForkReq* r = (ForkReq*)t->user;
    if (t->ok && !r->upstream_url[0] && repo_path() && !_stricmp(repo_path(), r->repo)) repo_set_fork_behavior(r->behavior);
    if (!t->ok && !task_was_cancelled(t))
        ui_error_show(r->upstream_url[0] ? "Adding the upstream remote failed" : "Saving the fork behavior failed", t->err.msg, nullptr);
    free(r);
}

static void fork_start(ForkReq* r, const char* label) {
    const TaskDesc d = { label, r->repo, TASK_WRITE, fork_work, fork_done, r };
    if (!task_start(&d)) free(r);
}

// `repo` may not be open yet (a clone just finished, its selection opens it before the next draw): the dialog shows
// once it is, and closes when another repository is open instead.
void fork_dialog_open(const char* repo) {
    s_fork_choice = 0;
    snprintf(s_fork_repo, sizeof(s_fork_repo), "%s", repo ? repo : "");
    ui_repo_bind_path(&s_fork_bind, s_fork_repo);
    s_fork_open = true;
}

static void fork_dialog() {
    ui_repo_keep(&s_fork_bind, &s_fork_open);
    if (!ui_modal_begin("##fork", "How are you planning to use this fork?", &s_fork_open, ui_px(470))) return;
    const RepoGitHub* gh = repo_github();
    ImGui::PushTextWrapPos(0.0f);
    if (gh->has_info && gh->info.has_parent) ImGui::Text("This repository is a fork of %s.", gh->info.parent.full_name);
    else ImGui::TextUnformatted("This repository is a fork.");
    ImGui::PopTextWrapPos();
    ui_form_gap();
    if (ImGui::RadioButton("To contribute to the parent repository", s_fork_choice == 0)) s_fork_choice = 0;
    ImGui::Indent(ui_px(26));
    ui_form_hint("Pull requests target the parent, and \"Update from default branch\" merges the parent's default branch.");
    ImGui::Unindent(ui_px(26));
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    if (ImGui::RadioButton("For my own purposes", s_fork_choice == 1)) s_fork_choice = 1;
    ImGui::Indent(ui_px(26));
    ui_form_hint("Pull requests and comparisons stay within this fork.");
    ImGui::Unindent(ui_px(26));
    ui_form_gap();
    ui_form_hint("You can change this later in Repository settings.");
    static const char* const buttons[] = { "Not now", "Continue" };
    if (ui_modal_buttons(buttons, 2, 1, 0) == 1) {
        ForkReq* r = (ForkReq*)calloc(1, sizeof(ForkReq));
        if (r) {
            snprintf(r->repo, sizeof(r->repo), "%s", s_fork_repo);
            r->behavior = s_fork_choice ? TBF_SELF : TBF_PARENT;
            fork_start(r, "Saving the fork behavior");
        }
    }
    ui_modal_end();
}

// ---- banners --------------------------------------------------------------------------------------------------------------

void github_banners() {
    if (!g_gh.ok) {
        static bool hidden;
        if (hidden) return;
        static const char* const actions[] = { "Download GitHub CLI" };
        const i32 r = ui_banner("##gh_missing", BANNER_WARN,
                                "GitHub CLI (gh) was not found: GitHub features (clone from your account, publish, checks) are off.",
                                actions, 1, true);
        if (r == 0) app_open_url("https://cli.github.com/");
        if (r == BANNER_CLOSE) hidden = true;
        return;
    }
    if (repo_state() != REPO_READY) return;
    const RepoGitHub* gh = repo_github();
    const GhAuthStatus* auth = repo_gh_auth();
    const RepoSnap* s = repo_snap();
    static char hidden_for[1024];       // banners closed for this repository (this session)
    static u8 hidden_mask;
    const char* path = repo_path() ? repo_path() : "";
    if (_stricmp(hidden_for, path)) {
        snprintf(hidden_for, sizeof(hidden_for), "%s", path);
        hidden_mask = 0;
    }
    char text[600];
    // A GitHub remote while gh has no working account for its host.
    if (gh->is_github && auth && !gh_auth_active(auth, gh->url.host) && !(hidden_mask & 1)) {
        snprintf(text, sizeof(text), "Sign in to %s with the GitHub CLI to push, pull and see checks with your account.", gh->url.host);
        static const char* const actions[] = { "Sign in" };
        const i32 r = ui_banner("##gh_signin", BANNER_INFO, text, actions, 1, true);
        if (r == 0) github_sign_in_open(gh->url.host);
        if (r == BANNER_CLOSE) hidden_mask |= 1;
    }
    if (!gh->has_info || !gh->info.fork || !gh->info.has_parent || !s) return;
    if (git_remotes_find(&s->remotes, "upstream") == ~0u && !(hidden_mask & 2)) {
        snprintf(text, sizeof(text), "This repository is a fork of %s, but has no \"upstream\" remote to get the parent's changes from.",
                 gh->info.parent.full_name);
        static const char* const actions[] = { "Add upstream remote" };
        const i32 r = ui_banner("##gh_upstream", BANNER_INFO, text, actions, 1, true);
        if (r == 0) {
            ForkReq* q = (ForkReq*)calloc(1, sizeof(ForkReq));
            if (q) {
                snprintf(q->repo, sizeof(q->repo), "%s", path);
                ghl_parent_url(repo_remote_url(s, "origin"), &gh->info.parent, q->upstream_url, sizeof(q->upstream_url));
                tbui_net_for_url(q->upstream_url, &q->net);
                fork_start(q, "Adding the upstream remote");
            }
        }
        if (r == BANNER_CLOSE) hidden_mask |= 2;
    } else if (gh->fork_behavior == TBF_UNSET && !(hidden_mask & 4)) {
        snprintf(text, sizeof(text), "This repository is a fork of %s. Are you contributing to it or using the fork for your own purposes?",
                 gh->info.parent.full_name);
        static const char* const actions[] = { "Choose" };
        const i32 r = ui_banner("##gh_fork", BANNER_INFO, text, actions, 1, true);
        if (r == 0) fork_dialog_open(path);
        if (r == BANNER_CLOSE) hidden_mask |= 4;
    }
}

// ---- commands -------------------------------------------------------------------------------------------------------------

static bool s_publish_first_open;
static UiRepoBind s_publish_first_repo;

static void publish_first_open() {
    ui_repo_bind(&s_publish_first_repo);
    s_publish_first_open = true;
}

void github_dialogs() {
    signin_dialog();
    auth_dialog();
    fork_dialog();
    ui_repo_keep(&s_publish_first_repo, &s_publish_first_open);
    if (ui_modal_begin("##publish_first", "Publish the branch first", &s_publish_first_open, ui_px(420))) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted("A pull request needs the branch on GitHub. Publish it, then create the pull request.");
        ImGui::PopTextWrapPos();
        static const char* const buttons[] = { "Cancel", "Publish branch" };
        if (ui_modal_buttons(buttons, 2, 1, 0) == 1) sync_start(TBO_PUBLISH_BRANCH, 0);
        ui_modal_end();
    }
}

static bool html_url(const RepoGitHub* gh, char* out, u32 cap) {
    if (gh->has_info && gh->info.repo.html_url[0]) return snprintf(out, cap, "%s", gh->info.repo.html_url) < (int)cap;
    return gh->parsed && gh_url_html(gh->url.host, gh->url.owner, gh->url.name, out, cap);
}

void cmd_view_on_github() {
    char url[600];
    const RepoGitHub* gh = repo_github();
    if (gh->is_github && html_url(gh, url, sizeof(url))) app_open_url(url);
    else ui_error_show("Not a GitHub repository", "This repository's \"origin\" remote isn't on GitHub (or gh doesn't know its host).", nullptr);
}

void cmd_create_pr() {
    const RepoSnap* s = repo_snap();
    const RepoGitHub* gh = repo_github();
    if (!s || !gh->is_github) {
        ui_error_show("Not a GitHub repository", "Pull requests need an \"origin\" remote on GitHub.", nullptr);
        return;
    }
    if (s_pull.found && s_pull_key[0]) {
        app_open_url(s_pull.html_url);
        return;
    }
    if (s->status.detached || s->status.initial) return;
    if (!s->status.upstream) {
        publish_first_open();
        return;
    }
    GhlPrTarget t;
    char url[1200];
    if (ghl_pr_target(&gh->url, gh->has_info ? &gh->info : nullptr, gh->fork_behavior, &t) && ghl_pr_compare_url(&t, repo_upstream_branch(s), url, sizeof(url)))
        app_open_url(url);
}

void cmd_compare_on_github() {
    const RepoSnap* s = repo_snap();
    const RepoGitHub* gh = repo_github();
    char base[600], branch[600], url[1300];
    if (!s || !gh->is_github || !html_url(gh, base, sizeof(base))) {
        ui_error_show("Not a GitHub repository", "This repository's \"origin\" remote isn't on GitHub.", nullptr);
        return;
    }
    const char* b = s->status.upstream ? repo_upstream_branch(s) : "";
    if (!b[0]) {
        publish_first_open();
        return;
    }
    if (gh_url_encode(b, true, branch, sizeof(branch)) && snprintf(url, sizeof(url), "%s/compare/%s", base, branch) < (int)sizeof(url)) app_open_url(url);
}

// ---- GitHub host choice (clone / publish) ----------------------------------------------------------------------------

static char s_dev_extra_host[256];      // dev (--open clone-host:<h> / publish-host:<h>): an extra Enterprise host

bool github_host_combo(const char* id, const char* label, char* host, u32 cap) {
    char hosts[GHL_HOSTS_MAX][256];
    const GhAuthStatus* auth = repo_gh_auth();
    u32 n = ghl_hosts(auth, hosts, GHL_HOSTS_MAX - 1);
    if (s_dev_extra_host[0]) snprintf(hosts[n++], sizeof(hosts[0]), "%s", s_dev_extra_host);
    bool known = false;
    for (u32 i = 0; i < n && !known; ++i) known = !_stricmp(hosts[i], host);
    if (!known) snprintf(host, cap, "github.com");
    if (n < 2) return false;
    bool changed = false;
    if (label) ui_form_label(label);
    ImGui::SetNextItemWidth(ui_px(280));
    if (ImGui::BeginCombo(id, host)) {
        for (u32 i = 0; i < n; ++i) {
            const bool on = auth && gh_auth_active(auth, hosts[i]);
            char label[320];
            snprintf(label, sizeof(label), "%s%s##%u", hosts[i], on ? "" : "  (not signed in)", i);
            if (ImGui::Selectable(label, !_stricmp(hosts[i], host)) && _stricmp(hosts[i], host)) {
                snprintf(host, cap, "%s", hosts[i]);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool github_dev_open(const char* name) {
    if (!strncmp(name, "clone-host:", 11) || !strncmp(name, "publish-host:", 13)) {
        const bool clone = name[0] == 'c';
        snprintf(s_dev_extra_host, sizeof(s_dev_extra_host), "%s", name + (clone ? 11 : 13));
        if (clone) {
            clone_dialog_open(CLONE_TAB_GITHUB, nullptr);
            clone_dialog_host(s_dev_extra_host);
        } else {
            publish_dialog_open();
            publish_dialog_host(s_dev_extra_host);
        }
        return true;
    }
    if (!strcmp(name, "signin")) github_sign_in_open("github.com");
    else if (!strcmp(name, "signin-done")) {
        github_sign_in_open("github.com");
        s_signin_step = SIGNIN_DONE;
        s_signin_ok = false;
        snprintf(s_signin_result, sizeof(s_signin_result), "The sign-in window closed, but github.com has no working account yet:\n"
                                                           "gh auth login exited with code 1");
    } else if (!strcmp(name, "auth-failed")) github_auth_failed("github.com", "remote: Invalid username or token.\nfatal: Authentication failed for 'https://github.com/octocat/Hello-World.git/'");
    else if (!strcmp(name, "fork")) fork_dialog_open(repo_path());
    else if (!strcmp(name, "checks")) s_dev_checks_popup = true;
    else if (!strcmp(name, "publish-first")) publish_first_open();
    else return false;
    return true;
}
