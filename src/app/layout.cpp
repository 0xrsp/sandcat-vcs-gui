#include "app/layout.h"
#include "app/app.h"
#include "app/repo.h"
#include "app/settings.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include "git/git.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void real_banners() {
    if (!g_git.ok) {
        static const char* const actions[] = { "Download Git", "Options" };
        const i32 r = ui_banner("##git_missing", BANNER_ERROR, g_git.error[0] ? g_git.error : "git was not found.", actions, 2, false);
        if (r == 0) app_open_url("https://git-scm.com/download/win");
        if (r == 1) cmd_options();
    }
    changes_banners();
    github_banners();
}

// --open <name>: a dialog / popup to open once the repository is ready (dev screenshots, see views.h).
static char s_dev_open[1100];
static u32 s_dev_frames;

void views_dev_open(const char* name) { snprintf(s_dev_open, sizeof(s_dev_open), "%s", name ? name : ""); }
bool views_dev_open_pending() { return s_dev_open[0] != 0; }

static void dev_open_poll() {
    if (!s_dev_open[0]) return;
    const u8 st = repo_state();
    if (st == REPO_OPENING || (st == REPO_READY && (!repo_snap() || repo_refreshing())) || ++s_dev_frames < 3) return;
    if (!toolbar_dev_open(s_dev_open) && !repo_dev_open(s_dev_open) && !branch_dev_open(s_dev_open) && !github_dev_open(s_dev_open)) {
        if (!strcmp(s_dev_open, "repo-settings")) cmd_repo_settings();
    }
    s_dev_open[0] = 0;
}

static void real_dialogs() {
    dev_open_poll();
    repo_dialogs();
    branch_dialogs();
    changes_dialogs();
    github_dialogs();
    history_dialogs();
}

const ViewTable g_views = {
    toolbar_repo_button, toolbar_branch_button, toolbar_sync_button, github_toolbar_right, real_banners, repo_welcome_view,
    repo_unavailable, repo_unavailable_view, changes_count, changes_sidebar, commit_box_height, commit_box, conflicts_active, conflicts_content, changes_content,
    compare_active, compare_sidebar, compare_content, history_sidebar, history_content, real_dialogs,
};

f32 layout_toolbar_height() { return floorf(ImGui::GetTextLineHeight() * 2.0f + ui_px(20)); }

static void vline(ImDrawList* dl, f32 x, f32 y0, f32 y1) {
    dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + 1.0f, y1), ImGui::GetColorU32(ImGuiCol_Border));
}

static void toolbar(const ViewTable* v, ImVec2 a, f32 w, f32 h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 repo_w = floorf(fminf(ui_px(270), w * 0.28f)), branch_w = floorf(fminf(ui_px(250), w * 0.25f));
    const f32 sync_w = floorf(fminf(ui_px(250), w * 0.25f));
    f32 x = a.x;
    ImGui::SetCursorScreenPos(ImVec2(x, a.y));
    v->toolbar_repo(ImVec2(repo_w, h));
    x += repo_w;
    vline(dl, x, a.y, a.y + h);
    ImGui::SetCursorScreenPos(ImVec2(x + 1.0f, a.y));
    v->toolbar_branch(ImVec2(branch_w, h));
    x += 1.0f + branch_w;
    vline(dl, x, a.y, a.y + h);
    ImGui::SetCursorScreenPos(ImVec2(x + 1.0f, a.y));
    v->toolbar_sync(ImVec2(sync_w, h));
    x += 1.0f + sync_w;
    vline(dl, x, a.y, a.y + h);
    if (a.x + w - x - 1.0f > 0.0f) {
        ImGui::SetCursorScreenPos(ImVec2(x + 1.0f, a.y));
        v->toolbar_right(ImVec2(a.x + w - x - 1.0f, h));
    }
    dl->AddRectFilled(ImVec2(a.x, a.y + h), ImVec2(a.x + w, a.y + h + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
}

static bool begin_pane(const char* id, ImVec2 pos, ImVec2 size) {
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_pal.card);
    const bool open = ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    return open;
}

static void sidebar(const ViewTable* v, f32 w, f32 h) {
    const char* labels[] = { "Changes", "History" };
    const u32 counts[] = { v->changes_count(), 0 };
    u8 tab = g_app.tab;
    if (ui_tabs("##tabs", labels, counts, 2, &tab)) g_app.tab = tab;
    const f32 rest = ImGui::GetContentRegionAvail().y;
    if (g_app.tab == TAB_CHANGES) {
        const f32 box_h = v->commit_box_height();
        ImGui::BeginChild("##changes_side", ImVec2(w, fmaxf(rest - box_h, 1.0f)), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        v->changes_sidebar();
        ImGui::EndChild();
        v->commit_box();
    } else {
        ImGui::BeginChild("##history_side", ImVec2(w, fmaxf(rest, 1.0f)), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (v->compare_active()) v->compare_sidebar();
        else v->history_sidebar();
        ImGui::EndChild();
    }
    (void)h;
}

void layout_draw(const ViewTable* v) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, g_pal.page);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();       // item spacing stays 0 for the panes; views push their own

    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = vp->WorkSize.x, th = layout_toolbar_height();
    toolbar(v, a, w, th);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + th + 1.0f));
    v->banners();
    const f32 body_y = ImGui::GetCursorScreenPos().y;
    const f32 body_h = fmaxf(a.y + vp->WorkSize.y - body_y, 1.0f);

    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (!app_has_repo()) {
        if (begin_pane("##welcome", ImVec2(a.x, body_y), ImVec2(w, body_h))) v->welcome();
        ImGui::EndChild();
    } else if (v->unavailable()) {
        if (begin_pane("##unavailable", ImVec2(a.x, body_y), ImVec2(w, body_h))) v->unavailable_view();
        ImGui::EndChild();
    } else {
        const f32 max_w = fmaxf(220.0f, w * 0.6f / ui_scale());
        if (g_settings.sidebar_width > max_w) g_settings.sidebar_width = max_w;
        const f32 sw = floorf(g_settings.sidebar_width * ui_scale());
        if (begin_pane("##sidebar", ImVec2(a.x, body_y), ImVec2(sw, body_h))) sidebar(v, sw, body_h);
        ImGui::EndChild();
        if (begin_pane("##content", ImVec2(a.x + sw + 1.0f, body_y), ImVec2(fmaxf(w - sw - 1.0f, 1.0f), body_h))) {
            if (g_app.tab == TAB_CHANGES) {
                if (v->conflicts_active()) v->conflicts_content();
                else v->changes_content();
            } else {
                if (v->compare_active()) v->compare_content();
                else v->history_content();
            }
        }
        ImGui::EndChild();
        // The grab is a small child submitted after the panes, so it is on top of their edges (draw + hover).
        const f32 grab = ui_px(7);
        ImGui::SetCursorScreenPos(ImVec2(a.x + sw - floorf(grab * 0.5f), body_y));
        ImGui::BeginChild("##split", ImVec2(grab, body_h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
        ImGui::SetCursorScreenPos(ImVec2(a.x + sw, body_y));
        if (ui_splitter("##splitter", &g_settings.sidebar_width, 220.0f, max_w, body_h)) settings_dirty();
        ImGui::EndChild();
    }
    ImGui::PopStyleVar();
    ImGui::End();
    v->dialogs();
}
