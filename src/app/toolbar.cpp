// Toolbar: current repository / current branch dropdowns and the sync button (Phase 2 H owns this file; the
// foundation shows the snapshot's data read-only).
#include "app/app.h"
#include "app/filter_list.h"
#include "app/repo.h"
#include "app/settings.h"
#include "app/views.h"
#include "app/widgets.h"
#include <stdio.h>
#include <string.h>

static FilterListState s_repo_list, s_branch_list;
static bool s_open_repo_list, s_open_branch_list;

static void repo_item(void*, u32 i, FilterListItem* out) {
    const RepoEntry& r = g_settings.repos[i];
    const char* slash = strrchr(r.path, '\\');
    const char* fslash = strrchr(r.path, '/');
    if (fslash > slash) slash = fslash;
    out->label = r.alias[0] ? r.alias : slash ? slash + 1 : r.path;
    out->detail = nullptr;
    out->section = 0;
    out->icon = ICON_REPO;
    out->current = (i32)i == g_settings.selected_repo;
}

void toolbar_repo_button(ImVec2 size) {
    const char* name = app_repo_name();
    const bool open = ImGui::IsPopupOpen("##repo_picker");
    UiToolbarButton b = { "repo", "Current repository", name ? name : "No repository", ICON_REPO, true, open, false, -1.0f };
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if (ui_toolbar_button(&b, size) || s_open_repo_list) {
        s_open_repo_list = false;
        filter_list_reset(&s_repo_list);
        ImGui::OpenPopup("##repo_picker");
    }
    if (filter_list_begin_popup("##repo_picker", ImVec2(a.x, a.y + size.y))) {
        static const char* const sections[] = { "Repositories" };
        const FilterListDesc d = { g_settings.repo_count, repo_item, nullptr, sections, 1, "Filter repositories",
                                   "No repositories yet: add one with Ctrl+O.", 0.0f };
        const i32 pick = filter_list_draw("##repos", &s_repo_list, &d, ui_px(380));
        if (pick >= 0) {
            g_settings.selected_repo = pick;
            settings_dirty();
            ImGui::CloseCurrentPopup();
        }
        filter_list_end_popup();
    }
}

// Branch picker rows: the default branch, other local branches, remote branches (snapshot order).
static u8 branch_section(const RepoSnap* s, const GitBranch& b) {
    if (b.remote_branch) return 2;
    return s->default_branch[0] && !strcmp(git_refs_str(&s->refs, b.name), s->default_branch) ? 0 : 1;
}

static u32 s_branch_order[4096];
static u32 s_branch_count;

static void branch_item(void*, u32 i, FilterListItem* out) {
    const RepoSnap* s = repo_snap();
    const GitBranch& b = s->refs.branches.data[s_branch_order[i]];
    static char ago[64];
    out->label = git_refs_str(&s->refs, b.name);
    out->detail = ui_time_ago(b.committer_time, ago, sizeof(ago));
    out->section = branch_section(s, b);
    out->icon = ICON_BRANCH;
    out->current = b.is_head;
}

void toolbar_branch_button(ImVec2 size) {
    const RepoSnap* s = repo_snap();
    char value[300], sha[16];
    const char* title = "Current branch";
    if (!s) {
        snprintf(value, sizeof(value), "%s", app_has_repo() ? "..." : "-");
    } else if (s->status.detached) {
        title = "Detached HEAD";
        snprintf(value, sizeof(value), "%s", repo_head_short(s, sha, sizeof(sha)));
    } else {
        snprintf(value, sizeof(value), "%s%s", repo_branch_name(s), s->status.initial ? " (no commits)" : "");
    }
    if (s && s->state.op == GIT_OP_REBASE) title = "Rebasing";
    const bool open = ImGui::IsPopupOpen("##branch_picker");
    UiToolbarButton b = { "branch", title, value, ICON_BRANCH, true, open, !s, -1.0f };
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if ((ui_toolbar_button(&b, size) || s_open_branch_list) && s) {
        s_open_branch_list = false;
        filter_list_reset(&s_branch_list);
        ImGui::OpenPopup("##branch_picker");
    }
    if (s && filter_list_begin_popup("##branch_picker", ImVec2(a.x, a.y + size.y))) {
        s_branch_count = 0;
        for (u8 sec = 0; sec < 3; ++sec)
            for (u32 i = 0; i < s->refs.branches.count && s_branch_count < ARRAY_COUNT(s_branch_order); ++i)
                if (branch_section(s, s->refs.branches.data[i]) == sec) s_branch_order[s_branch_count++] = i;
        static const char* const sections[] = { "Default branch", "Branches", "Remote branches" };
        const FilterListDesc d = { s_branch_count, branch_item, nullptr, sections, 3, "Filter branches", "No branches match.", 0.0f };
        if (filter_list_draw("##branches", &s_branch_list, &d, ui_px(400)) >= 0) {
            ImGui::CloseCurrentPopup();
            app_todo("Switching branches");
        }
        filter_list_end_popup();
    }
}

void toolbar_sync_button(ImVec2 size) {
    const RepoSnap* s = repo_snap();
    char title[128], value[200], ago[64];
    u8 icon = ICON_SYNC;
    void (*action)() = cmd_fetch;
    if (!s) {
        snprintf(title, sizeof(title), "Last fetched: never");
        snprintf(value, sizeof(value), "Fetch origin");
    } else {
        const char* remote = repo_upstream_remote(s);
        if (!remote[0]) remote = s->remotes.remotes.count ? git_remotes_str(&s->remotes, s->remotes.remotes.data[0].name) : "";
        snprintf(title, sizeof(title), "Last fetched %s", ui_time_ago(s->last_fetched, ago, sizeof(ago)));
        if (!s->remotes.remotes.count) {
            icon = ICON_PUBLISH;
            snprintf(title, sizeof(title), "Publish this repository to GitHub");
            snprintf(value, sizeof(value), "Publish repository");
            action = nullptr;
        } else if (!s->status.upstream && !s->status.detached && !s->status.initial) {
            icon = ICON_PUBLISH;
            snprintf(title, sizeof(title), "Publish this branch to %s", remote);
            snprintf(value, sizeof(value), "Publish branch");
            action = nullptr;
        } else if (s->status.has_ab && s->status.behind) {
            icon = ICON_PULL;
            action = cmd_pull;
            if (s->status.ahead) snprintf(value, sizeof(value), "Pull %s  \xE2\x86\x93%u \xE2\x86\x91%u", remote, s->status.behind, s->status.ahead);
            else snprintf(value, sizeof(value), "Pull %s  \xE2\x86\x93%u", remote, s->status.behind);
        } else if (s->status.has_ab && s->status.ahead) {
            icon = ICON_PUSH;
            action = cmd_push;
            snprintf(value, sizeof(value), "Push %s  \xE2\x86\x91%u", remote, s->status.ahead);
        } else {
            snprintf(value, sizeof(value), "Fetch %s", remote);
        }
    }
    UiToolbarButton b = { "sync", title, value, icon, false, false, !s, -1.0f };
    if (ui_toolbar_button(&b, size)) {
        if (action) action();
        else app_todo("Publishing");
    }
}

void cmd_show_repo_list() { s_open_repo_list = true; }
void cmd_show_branch_list() { s_open_branch_list = true; }
void cmd_push() { app_todo("Push"); }
void cmd_pull() { app_todo("Pull"); }
void cmd_fetch() { app_todo("Fetch"); }
