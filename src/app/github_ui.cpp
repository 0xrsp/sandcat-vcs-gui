// GitHub: CI checks in the toolbar, GitHub banners, pull requests, view on GitHub (Phase 2 H owns this file).
#include "app/app.h"
#include "app/repo.h"
#include "app/views.h"
#include "app/widgets.h"
#include "gh/gh.h"
#include <stdio.h>

void github_toolbar_right(ImVec2) {}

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
    // A GitHub remote while gh has no working account for its host.
    const RepoGitHub* gh = repo_github();
    const GhAuthStatus* auth = repo_gh_auth();
    if (!gh->is_github || !auth || gh_auth_active(auth, gh->url.host)) return;
    static bool hidden;
    if (hidden) return;
    char text[400];
    snprintf(text, sizeof(text), "Sign in to %s with the GitHub CLI to push, pull and see checks with your account.", gh->url.host);
    static const char* const actions[] = { "Sign in" };
    const i32 r = ui_banner("##gh_signin", BANNER_INFO, text, actions, 1, true);
    if (r == 0) app_todo("Signing in to GitHub");
    if (r == BANNER_CLOSE) hidden = true;
}

void github_dialogs() {}

void cmd_view_on_github() {
    const RepoGitHub* gh = repo_github();
    if (gh->has_info && gh->info.repo.html_url[0]) app_open_url(gh->info.repo.html_url);
    else app_todo("View on GitHub (no GitHub remote known yet)");
}
void cmd_create_pr() { app_todo("Create pull request"); }
void cmd_compare_on_github() { app_todo("Compare on GitHub"); }
