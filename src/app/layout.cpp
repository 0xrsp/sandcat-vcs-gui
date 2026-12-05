#include "app/layout.h"
#include "app/app.h"
#include "app/chrome.h"
#include "app/dev_script.h"
#include "app/icons.h"
#include "app/nav.h"
#include "app/repo.h"
#include "app/settings.h"
#include "app/toolbar_ui.h"
#include "app/update.h"
#include "app/views.h"
#include "app/widgets.h"
#include "git/git.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void real_banners() {
    update_banners();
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

static bool nav_dev_open(const char* name) {
    if (!strcmp(name, "repo-list")) cmd_show_repo_list();
    else if (!strcmp(name, "branch-list")) cmd_show_branch_list();
    else if (!strncmp(name, "nav-menu:", 9)) nav_dev_menu(name + 9);
    else if (!strncmp(name, "nav-stash:", 10)) {
        char spec[64];
        snprintf(spec, sizeof(spec), "stashes/#%s", name + 10);
        nav_dev_click(spec);
    } else return false;
    return true;
}

static void dev_open_poll() {
    if (!s_dev_open[0]) return;
    const u8 st = repo_state();
    if (st == REPO_OPENING || (st == REPO_READY && (!repo_snap() || repo_refreshing())) || ++s_dev_frames < 3) return;
    if (!nav_dev_open(s_dev_open) && !actionbar_dev_open(s_dev_open) && !toolbar_dev_open(s_dev_open) && !repo_dev_open(s_dev_open) &&
        !branch_dev_open(s_dev_open) && !worktree_dev_open(s_dev_open) && !github_dev_open(s_dev_open)) {
        if (!strcmp(s_dev_open, "repo-settings")) cmd_repo_settings();
    }
    s_dev_open[0] = 0;
}

static void real_dialogs() {
    dev_open_poll();
    repo_dialogs();
    branch_dialogs();
    worktree_dialogs();
    changes_dialogs();
    github_dialogs();
    history_dialogs();
    nav_dialogs();
}

const ViewTable g_views = {
    actionbar_real, nav_real, statusbar_real, real_banners, repo_welcome_view, repo_unavailable, repo_unavailable_view,
    changes_count, changes_sidebar, commit_box_height, commit_box, conflicts_active, conflicts_content, changes_content,
    compare_active, compare_sidebar, compare_content, history_sidebar, history_content, nav_content_active, nav_content,
    nav_content_close, real_dialogs,
};

// ---- pieces -----------------------------------------------------------------------------------------------------------

static bool begin_pane(const char* id, ImVec2 pos, ImVec2 size, ImVec4 bg) {
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
    const bool open = ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    return open;
}

// "Changes (N) | History": compact tabs at the top of the middle pane, left-aligned; as tall as the header strips of
// the other panes (navigation filter, diff / commit header), so their bottom lines meet.
static void tab_strip(const ViewTable* v, f32 w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 h = theme_header_height();
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ui_col(g_pal.outline_variant));
    static const char* const labels[] = { "Changes", "History" };
    const u32 counts[] = { v->changes_count(), 0 };
    const f32 small = theme_font_size(0.8f) * ImGui::GetStyle().FontScaleMain * theme_scale();
    f32 x = a.x + ui_px(4);
    for (u32 i = 0; i < 2; ++i) {
        const bool on = g_app.tab == i;
        char num[16] = {};
        f32 pill = 0.0f;
        if (counts[i]) {
            snprintf(num, sizeof(num), "%u", counts[i]);
            pill = g_fonts.medium->CalcTextSizeA(small, FLT_MAX, 0.0f, num).x + ui_px(10);
        }
        ImGui::PushFont(on ? g_fonts.medium : g_fonts.regular, 0.0f);
        const f32 lw = ImGui::CalcTextSize(labels[i]).x;
        const f32 tw = floorf(ui_px(10) * 2.0f + lw + (pill > 0.0f ? ui_px(6) + pill : 0.0f));
        ImGui::SetCursorScreenPos(ImVec2(x, a.y));
        ImGui::PushID((int)i);
        dev_item_label(labels[i]);
        if (ImGui::InvisibleButton("##tab", ImVec2(tw, h))) g_app.tab = (u8)i;
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hov && !on) dl->AddRectFilled(ImVec2(x, a.y), ImVec2(x + tw, a.y + h - 1.0f), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.04f)));
        const f32 ty = floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
        dl->AddText(ImVec2(x + ui_px(10), ty), ui_col(on || hov ? g_pal.on_surface : g_pal.on_surface_variant), labels[i]);
        ImGui::PopFont();
        if (pill > 0.0f) {
            const f32 ph = floorf(small + ui_px(3)), px = x + ui_px(10) + lw + ui_px(6), py = floorf(a.y + (h - ph) * 0.5f);
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pill, py + ph), ui_col(on ? theme_mix(g_pal.card, g_pal.primary, 0.20f) : g_pal.container_highest),
                              ph * 0.5f);
            dl->AddText(g_fonts.medium, small, ImVec2(floorf(px + ui_px(5)), floorf(py + (ph - small) * 0.5f)),
                        ui_col(on ? g_pal.primary : g_pal.on_surface_variant), num);
        }
        if (on) dl->AddRectFilled(ImVec2(x + ui_px(4), a.y + h - ui_px(2)), ImVec2(x + tw - ui_px(4), a.y + h), ui_col(g_pal.primary));
        x += tw;
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
}

static void middle(const ViewTable* v, f32 w) {
    tab_strip(v, w);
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
}

static void content(const ViewTable* v) {
    v->banners();
    if (v->nav_content_active()) {
        v->nav_content();
        return;
    }
    if (g_app.tab == TAB_CHANGES) {
        if (v->conflicts_active()) v->conflicts_content();
        else v->changes_content();
    } else {
        if (v->compare_active()) v->compare_content();
        else v->history_content();
    }
}

// A splitter on the right edge of a pane ending at x: drags *width (100 % pixels).
static void splitter(const char* id, f32 x, f32 y, f32 h, f32* width, f32 min_w, f32 max_w) {
    const f32 grab = ui_px(7);
    ImGui::SetCursorScreenPos(ImVec2(x - floorf(grab * 0.5f), y));
    ImGui::BeginChild(id, ImVec2(grab, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ui_splitter("##grab", width, min_w, fmaxf(max_w, min_w), h);
    ImGui::EndChild();
}

i32 layout_empty(u8 icon, const char* title, const char* text, const char* const* buttons, u32 count) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    const f32 col_w = fminf(avail.x - ui_px(32), ui_px(560));
    const f32 x0 = floorf(a.x + (avail.x - col_w) * 0.5f);
    f32 y = floorf(a.y + fmaxf(ui_px(16), avail.y * 0.22f));
    const f32 is = ui_px(22);
    icon_draw(dl, icon, ImVec2(floorf(x0 + is * 0.5f), floorf(y + is * 0.5f)), is, ui_col(g_pal.on_surface_variant));
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.15f));
    ui_text_ellipsis(dl, ImVec2(x0 + is + ui_px(10), floorf(y + (is - ImGui::GetTextLineHeight()) * 0.5f)), col_w - is - ui_px(10), title,
                     ui_col(g_pal.on_surface));
    ImGui::PopFont();
    y += is + ui_px(8);
    if (text && text[0]) {
        ImGui::SetCursorScreenPos(ImVec2(x0, y));
        ImGui::PushTextWrapPos(x0 - ImGui::GetWindowPos().x + col_w);
        ImGui::PushStyleColor(ImGuiCol_Text, g_pal.on_surface_variant);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        y = ImGui::GetCursorScreenPos().y + ui_px(8);
    }
    i32 r = -1;
    f32 x = x0;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui_px(10), ImGui::GetStyle().FramePadding.y));
    for (u32 i = 0; i < count; ++i) {
        const f32 bw = ImGui::CalcTextSize(buttons[i], nullptr, true).x + ui_px(20);
        if (i && x + bw > x0 + col_w) {
            x = x0;
            y += ImGui::GetFrameHeight() + ui_px(6);
        }
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::PushID((int)i);
        if (i == 0) theme_primary_push();
        if (ImGui::Button(buttons[i])) r = (i32)i;
        if (i == 0) theme_primary_pop();
        ImGui::PopID();
        x += bw + ui_px(6);
    }
    ImGui::PopStyleVar();
    return r;
}

// ---- the frame ----------------------------------------------------------------------------------------------------------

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
    const f32 w = vp->WorkSize.x, ab_h = actionbar_height(), sb_h = statusbar_height();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    v->actionbar(ImVec2(w, ab_h));
    dl->AddRectFilled(ImVec2(a.x, a.y + ab_h), ImVec2(a.x + w, a.y + ab_h + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    const f32 body_y = a.y + ab_h + 1.0f;
    const f32 body_h = fmaxf(a.y + vp->WorkSize.y - sb_h - body_y, 1.0f);

    // Pane widths (100 % pixels in the settings); a narrow window shrinks the middle, then the navigation pane.
    const f32 sc = ui_scale();
    const f32 nav_min = 140.0f, mid_min = 220.0f, right_min = 300.0f;
    f32 nav_u = fminf(fmaxf(g_settings.nav_width, nav_min), 600.0f);
    f32 mid_u = fmaxf(g_settings.sidebar_width, mid_min);
    const f32 total_u = w / sc;
    if (nav_u + mid_u + right_min > total_u) mid_u = fmaxf(mid_min, total_u - nav_u - right_min);
    if (nav_u + mid_u + right_min > total_u) nav_u = fmaxf(nav_min, total_u - mid_u - right_min);
    const f32 nav_w = floorf(nav_u * sc);

    static u8 last_tab = TAB_CHANGES;
    if (g_app.tab != last_tab) {
        last_tab = g_app.tab;
        v->nav_content_close();
    }

    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (begin_pane("##nav", ImVec2(a.x, body_y), ImVec2(nav_w, body_h), theme_mix(g_pal.page, g_pal.card, 0.5f))) v->nav();
    ImGui::EndChild();
    const f32 x1 = a.x + nav_w + 1.0f;
    if (!app_has_repo() || v->unavailable()) {
        if (begin_pane("##empty", ImVec2(x1, body_y), ImVec2(fmaxf(a.x + w - x1, 1.0f), body_h), g_pal.card)) {
            if (!g_app.demo) update_banners();
            if (!app_has_repo()) v->welcome();
            else v->unavailable_view();
        }
        ImGui::EndChild();
    } else {
        const f32 mid_w = floorf(mid_u * sc);
        if (begin_pane("##middle", ImVec2(x1, body_y), ImVec2(mid_w, body_h), g_pal.card)) {
            middle(v, mid_w);
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) v->nav_content_close();
        }
        ImGui::EndChild();
        const f32 x2 = x1 + mid_w + 1.0f;
        if (begin_pane("##content", ImVec2(x2, body_y), ImVec2(fmaxf(a.x + w - x2, 1.0f), body_h), g_pal.card)) content(v);
        ImGui::EndChild();
        // Grabs are submitted after the panes, so they are on top of their edges (draw + hover).
        f32 m = mid_u;
        splitter("##split_mid", x1 + mid_w, body_y, body_h, &m, mid_min, total_u - nav_u - right_min);
        if (m != mid_u) {
            g_settings.sidebar_width = m;
            settings_dirty();
        }
    }
    f32 n = nav_u;
    splitter("##split_nav", a.x + nav_w, body_y, body_h, &n, nav_min, fminf(600.0f, total_u - mid_u - right_min));
    if (n != nav_u) {
        g_settings.nav_width = n;
        settings_dirty();
    }
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + vp->WorkSize.y - sb_h));
    v->statusbar(ImVec2(w, sb_h));
    ImGui::End();
    v->dialogs();
}
