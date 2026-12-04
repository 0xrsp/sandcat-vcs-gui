// GitHub: CI checks in the toolbar, GitHub banners, pull requests, view on GitHub (Phase 2 H owns this file).
#include "app/app.h"
#include "app/views.h"
#include "app/widgets.h"
#include "gh/gh.h"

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
    }
}

void github_dialogs() {}
void cmd_view_on_github() { app_todo("View on GitHub"); }
void cmd_create_pr() { app_todo("Create pull request"); }
void cmd_compare_on_github() { app_todo("Compare on GitHub"); }
