// The toolbar row (chrome.h): icon + label buttons for the everyday commands in groups (sync | branch | open |
// pull request), CI checks and the gh account at the right, a thin progress strip along the bottom while a sync runs.
// Groups lose their labels (icons + tooltips stay) from the right when the window is too narrow.
#include "app/app.h"
#include "app/chrome.h"
#include "app/dev_script.h"
#include "app/hotkeys.h"
#include "app/icons.h"
#include "app/nav.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {
struct AbButton {
    u8 action;
    u8 icon;
    const char* label;
    char count[24];             // "↓2" (accent, after the label)
    u8 group;
    u8 cmd;                     // hotkeys.h Cmd for the tooltip's keys (CMD_COUNT = none)
    const char* tip;
    bool small;                 // icon-only always (▾, cancel)
};
}  // namespace

static bool s_force_menu_request;

f32 actionbar_height() { return theme_toolbar_height(); }

static f32 chip_icon_size(bool avatar) { return avatar ? ui_px(20) : ui_px(13); }

f32 chrome_chip_width(const char* text, bool avatar) {
    return floorf(ui_px(6) + chip_icon_size(avatar) + ui_px(6) + ImGui::CalcTextSize(text).x + ui_px(7));
}

u32 chrome_avatar_px() { return (u32)floorf(chip_icon_size(true) + 0.5f); }

bool chrome_chip(const char* id, u8 icon, ImU32 icon_col, const char* text, ImU32 text_col, f32 h, bool open, ImTextureID avatar) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool pic = avatar != ImTextureID_Invalid;
    const f32 w = chrome_chip_width(text, pic);
    dev_item_label(text);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    if (hov || held || open)
        dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), ui_col(theme_mix(g_pal.page, g_pal.on_surface, held ? 0.14f : 0.08f)), ui_px(4));
    const f32 is = chip_icon_size(pic), cx = floorf(a.x + ui_px(6) + is * 0.5f), cy = floorf(a.y + h * 0.5f);
    if (pic) {
        const ImVec2 p0(cx - floorf(is * 0.5f), cy - floorf(is * 0.5f)), p1(p0.x + is, p0.y + is);
        dl->AddImageRounded(ImTextureRef(avatar), p0, p1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, is * 0.5f);
        dl->AddCircle(ImVec2(p0.x + is * 0.5f, p0.y + is * 0.5f), is * 0.5f, ui_col(g_pal.outline_variant), 0, 1.0f);
    } else {
        icon_draw(dl, icon, ImVec2(cx, cy), is, icon_col);
    }
    dl->AddText(ImVec2(a.x + ui_px(6) + is + ui_px(6), floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), text_col, text);
    return pressed;
}

void chrome_chip_divider(f32 h) {
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 x = floorf(a.x);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, a.y + ui_px(4)), ImVec2(x + 1.0f, a.y + h - ui_px(4)), ui_col(g_pal.outline_variant));
}
void actionbar_force_menu_open() { s_force_menu_request = true; }

static f32 button_width(const AbButton& b, bool labels) {
    const f32 pad = ui_px(6), is = ui_px(14);
    if (b.small) return floorf(is + ui_px(8));
    f32 w = pad * 2.0f + is;
    if (labels) w += ui_px(4) + ImGui::CalcTextSize(b.label).x;
    if (b.count[0]) {
        ImGui::PushFont(g_fonts.medium, 0.0f);
        w += ui_px(4) + ImGui::CalcTextSize(b.count).x;
        ImGui::PopFont();
    }
    return floorf(w);
}

// Draws one button at (x, y); true when clicked. Right-click sets *right.
static bool draw_button(const AbButton& b, bool labels, bool enabled, f32 x, f32 y, f32 bh, bool* right) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 w = button_width(b, labels);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(b.action * 2 + (b.small ? 1 : 0));
    if (!enabled) ImGui::BeginDisabled();
    dev_item_label(b.label);
    const bool pressed = ImGui::InvisibleButton("##ab", ImVec2(w, bh));
    const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), held = ImGui::IsItemActive();
    if (right) *right = enabled && ImGui::IsItemClicked(ImGuiMouseButton_Right);
    if (!enabled) ImGui::EndDisabled();
    ImGui::PopID();
    if (enabled && (hov || held))
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + bh), ui_col(theme_mix(g_pal.page, g_pal.on_surface, held ? 0.14f : 0.08f)), ui_px(4));
    const ImU32 fg = enabled ? ui_col(g_pal.on_surface) : theme_mix_u32(g_pal.on_surface, g_pal.page, 0.55f);
    const ImU32 icon_col = enabled ? ui_col(b.action == AB_CANCEL ? g_pal.error : g_pal.on_surface_variant) : fg;
    const f32 is = ui_px(14), cy = floorf(y + bh * 0.5f);
    f32 tx = b.small ? x + floorf((w - is) * 0.5f) : x + ui_px(6);
    icon_draw(dl, b.icon, ImVec2(floorf(tx + is * 0.5f), cy), b.small ? ui_px(11) : is, icon_col);
    tx += is;
    const f32 ty = floorf(y + (bh - ImGui::GetTextLineHeight()) * 0.5f);
    if (labels && !b.small) {
        tx += ui_px(4);
        dl->AddText(ImVec2(tx, ty), fg, b.label);
        tx += ImGui::CalcTextSize(b.label).x;
    }
    if (b.count[0]) {
        ImGui::PushFont(g_fonts.medium, 0.0f);
        dl->AddText(ImVec2(tx + ui_px(4), ty), enabled ? ui_col(g_pal.primary) : fg, b.count);
        ImGui::PopFont();
    }
    if (hov && !ImGui::IsPopupOpen("##ab_force")) {
        char keys[48] = {};
        if (b.cmd < CMD_COUNT) cmd_keys(b.cmd, keys, sizeof(keys));
        if (keys[0]) theme_tooltip("%s  (%s)", b.tip, keys);
        else theme_tooltip("%s", b.tip);
    }
    return pressed && enabled;
}

u8 actionbar_draw(const AbState* st, ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 h = size.y, bh = h - theme_px(6), y = a.y + floorf((h - bh) * 0.5f);
    char tip_fetch[160], tip_pull[160], tip_push[160], tip_force[160], tip_pr[160];
    const char* remote = st->remote && st->remote[0] ? st->remote : "origin";
    snprintf(tip_fetch, sizeof(tip_fetch), "Fetch %s: get its new commits without changing your branch", remote);
    snprintf(tip_pull, sizeof(tip_pull), "Pull from %s%s", remote, st->behind ? "" : " (nothing new fetched)");
    static const char* const push_labels[] = { "Push", "Publish", "Publish" };
    if (st->push_kind == AB_PUSH_PUBLISH_REPO) snprintf(tip_push, sizeof(tip_push), "Publish this repository to GitHub");
    else if (st->push_kind == AB_PUSH_PUBLISH_BRANCH) snprintf(tip_push, sizeof(tip_push), "Publish this branch to %s", remote);
    else snprintf(tip_push, sizeof(tip_push), "Push to %s%s", remote, st->diverged ? " (diverged: right-click to force push)" : "");
    snprintf(tip_force, sizeof(tip_force), "Force push to %s...", remote);
    if (st->pr_number) snprintf(tip_pr, sizeof(tip_pr), "Open pull request #%llu", (unsigned long long)st->pr_number);
    else snprintf(tip_pr, sizeof(tip_pr), "Create a pull request for this branch on GitHub");
    char pr_label[32];
    if (st->pr_number) snprintf(pr_label, sizeof(pr_label), "PR #%llu", (unsigned long long)st->pr_number);
    else snprintf(pr_label, sizeof(pr_label), "Pull request");

    AbButton bs[16];
    u32 n = 0;
    auto add = [&](u8 action, u8 icon, const char* label, u8 group, u8 cmd, const char* tip, bool small = false) -> AbButton& {
        AbButton& b = bs[n++];
        b = {};
        b.action = action, b.icon = icon, b.label = label, b.group = group, b.cmd = cmd, b.tip = tip, b.small = small;
        return b;
    };
    add(AB_FETCH, ICON_SYNC, "Fetch", 0, CMD_FETCH, tip_fetch);
    AbButton& pull = add(AB_PULL, ICON_PULL, "Pull", 0, CMD_PULL, tip_pull);
    if (st->behind) snprintf(pull.count, sizeof(pull.count), "\xE2\x86\x93%u", st->behind);
    AbButton& push = add(AB_PUSH, st->push_kind == AB_PUSH_PUSH ? ICON_PUSH : ICON_PUBLISH, push_labels[st->push_kind < 3 ? st->push_kind : 0], 0, CMD_PUSH, tip_push);
    if (st->ahead && st->push_kind == AB_PUSH_PUSH) snprintf(push.count, sizeof(push.count), "\xE2\x86\x91%u", st->ahead);
    if (st->diverged) add(AB_FORCE_PUSH, ICON_CHEVRON_DOWN, "Force push", 0, CMD_FORCE_PUSH, tip_force, true);
    if (st->busy) add(AB_CANCEL, ICONX_CANCEL, "Cancel", 0, CMD_COUNT, st->busy_text ? st->busy_text : "Cancel", true);
    add(AB_NEW_BRANCH, ICON_BRANCH, "New branch", 1, CMD_NEW_BRANCH, "Create a branch");
    add(AB_MERGE, ICONX_MERGE, "Merge", 1, CMD_MERGE_INTO_CURRENT, "Merge a branch into the current one...");
    add(AB_REBASE, ICONX_REBASE, "Rebase", 1, CMD_REBASE_CURRENT, "Rebase the current branch onto another...");
    add(AB_STASH, ICONX_STASH, "Stash", 1, CMD_STASH_ALL, "Stash all changes (kept for this branch)");
    add(AB_POP, ICONX_POP, "Pop", 1, CMD_POP_STASH, "Restore the stash of this branch (else the newest stash)");
    add(AB_TERMINAL, ICONX_TERMINAL, "Terminal", 2, CMD_OPEN_SHELL, "Open a terminal in the repository");
    add(AB_EXPLORER, ICON_FOLDER, "Explorer", 2, CMD_SHOW_IN_EXPLORER, "Show the repository in Explorer");
    add(AB_EDITOR, ICONX_EDITOR, "Editor", 2, CMD_OPEN_EDITOR, "Open the repository in your editor");
    add(AB_PR, ICONX_PR, pr_label, 3, CMD_CREATE_PR, tip_pr);

    // Labels per group: drop them right to left until the row fits.
    const f32 margin = ui_px(6), gap = ui_px(1), sep = ui_px(11);
    const f32 chips_w = st->chips ? st->chips(bh, true) : 0.0f;
    bool labels[4] = { true, true, true, true };
    static const u8 drop_order[] = { 2, 3, 1, 0 };
    for (u32 k = 0; k <= ARRAY_COUNT(drop_order); ++k) {
        f32 total = margin * 2.0f + chips_w + sep * 3.0f;
        for (u32 i = 0; i < n; ++i) total += button_width(bs[i], labels[bs[i].group]) + gap;
        if (total <= size.x || k == ARRAY_COUNT(drop_order)) break;
        labels[drop_order[k]] = false;
    }

    u8 result = AB_NONE;
    f32 x = a.x + margin;
    f32 push_x = x;
    for (u32 i = 0; i < n; ++i) {
        const AbButton& b = bs[i];
        if (i && b.group != bs[i - 1].group) {
            dl->AddRectFilled(ImVec2(floorf(x + sep * 0.5f - gap), y + ui_px(4)), ImVec2(floorf(x + sep * 0.5f - gap) + 1.0f, y + bh - ui_px(4)),
                              ui_col(g_pal.outline_variant));
            x += sep;
        }
        if (b.action == AB_PUSH) push_x = x;
        bool right = false;
        const bool enabled = st->enabled[b.action];
        if (draw_button(b, labels[b.group], enabled, x, y, bh, b.action == AB_PUSH ? &right : nullptr)) {
            if (b.action == AB_FORCE_PUSH) s_force_menu_request = true;
            else result = b.action;
        }
        if (right && st->enabled[AB_FORCE_PUSH]) s_force_menu_request = true;
        x += button_width(b, labels[b.group]) + gap;
    }
    if (st->chips) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + size.x - margin - chips_w, y));
        st->chips(bh, false);
    }

    // Force push menu under Push (diverged branches only).
    if (s_force_menu_request && st->enabled[AB_FORCE_PUSH]) ImGui::OpenPopup("##ab_force");
    s_force_menu_request = false;
    ImGui::SetNextWindowPos(ImVec2(push_x, a.y + h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(8), ui_px(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(8), ui_px(4)));
    if (ImGui::BeginPopup("##ab_force")) {
        char label[300];
        snprintf(label, sizeof(label), "Force push to %s...", remote);
        if (ImGui::MenuItem(label)) result = AB_FORCE_PUSH;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui_px(300));
        ImGui::TextColored(g_pal.on_surface_variant, "Overwrites the remote branch with yours (after rebasing or amending pushed commits).");
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);

    // Progress strip along the bottom edge.
    if (st->busy) {
        const f32 sh = ui_px(2), sy = a.y + h - sh;
        dl->AddRectFilled(ImVec2(a.x, sy), ImVec2(a.x + size.x, a.y + h), ui_col(g_pal.container_highest));
        if (st->fraction >= 0.0f) {
            dl->AddRectFilled(ImVec2(a.x, sy), ImVec2(a.x + size.x * fminf(st->fraction, 1.0f), a.y + h), ui_col(g_pal.primary));
        } else {
            const f32 t = (f32)fmod(ImGui::GetTime() * 0.6, 1.0), seg = size.x * 0.25f;
            const f32 x0 = a.x - seg + (size.x + seg) * t;
            dl->AddRectFilled(ImVec2(fmaxf(x0, a.x), sy), ImVec2(fminf(x0 + seg, a.x + size.x), a.y + h), ui_col(g_pal.primary));
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(size.x, 0.0f));
    return result;
}

// ---- real -------------------------------------------------------------------------------------------------------------

static f32 real_chips(f32 h, bool measure) {
    const f32 gap = ui_px(11);
    const f32 c = github_checks_chip(h, true), acc = github_account_chip(h, true);
    const f32 total = c + (c > 0.0f ? gap : 0.0f) + acc;
    if (measure) return total;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (c > 0.0f) {
        github_checks_chip(h, false);
        ImGui::SetCursorScreenPos(ImVec2(p.x + c + floorf(gap * 0.5f), p.y));
        chrome_chip_divider(h);
        ImGui::SetCursorScreenPos(ImVec2(p.x + c + gap, p.y));
    }
    github_account_chip(h, false);
    return total;
}

void actionbar_real(ImVec2 size) {
    const RepoSnap* s = app_has_repo() && repo_state() == REPO_READY ? repo_snap() : nullptr;
    sync_auto_fetch();
    github_poll_frame();
    AbState st = {};
    const TbSync sync = toolbar_sync_state(s);
    TaskInfo info;
    u8 op = 0;
    st.busy = sync_progress(&info, &op);
    st.fraction = info.fraction;
    char busy_text[300];
    snprintf(busy_text, sizeof(busy_text), "Cancel: %s%s%s", info.label, info.text[0] ? " - " : "", info.text);
    st.busy_text = busy_text;
    st.remote = tbui_main_remote(s);
    st.chips = real_chips;
    const bool has_repo = app_has_repo();
    if (s) {
        const GitStatus& gs = s->status;
        const bool idle = !st.busy;
        const bool on_branch = !gs.detached && !gs.initial;
        st.ahead = gs.has_ab ? gs.ahead : 0;
        st.behind = gs.has_ab ? gs.behind : 0;
        st.push_kind = sync.kind == TBS_PUBLISH_REPO ? AB_PUSH_PUBLISH_REPO : sync.kind == TBS_PUBLISH_BRANCH ? AB_PUSH_PUBLISH_BRANCH : AB_PUSH_PUSH;
        st.diverged = sync.diverged && idle;
        st.enabled[AB_FETCH] = idle && s->remotes.remotes.count;
        st.enabled[AB_PULL] = idle && on_branch && gs.upstream && !s->state.op;
        st.enabled[AB_PUSH] = idle && (st.push_kind != AB_PUSH_PUSH || (on_branch && st.ahead));
        st.enabled[AB_FORCE_PUSH] = st.diverged;
        st.enabled[AB_NEW_BRANCH] = true;
        st.enabled[AB_MERGE] = on_branch && s->refs.branches.count > 1;
        st.enabled[AB_REBASE] = on_branch && s->refs.branches.count > 1;
        st.enabled[AB_STASH] = repo_worktree_dirty(s) && !s->state.op && !gs.conflicted;
        st.enabled[AB_POP] = nav_can_pop_stash();
        st.enabled[AB_PR] = repo_github()->is_github && on_branch;
        st.pr_number = github_pr_number();
    }
    st.enabled[AB_TERMINAL] = st.enabled[AB_EXPLORER] = st.enabled[AB_EDITOR] = has_repo;
    st.enabled[AB_CANCEL] = st.busy;
    switch (actionbar_draw(&st, size)) {
        case AB_FETCH: cmd_fetch(); break;
        case AB_PULL: cmd_pull(); break;
        case AB_PUSH: cmd_push(); break;
        case AB_FORCE_PUSH: sync_force_push_ask(); break;
        case AB_NEW_BRANCH: cmd_new_branch(); break;
        case AB_MERGE: cmd_merge_into_current(); break;
        case AB_REBASE: cmd_rebase_current(); break;
        case AB_STASH: cmd_stash_all(); break;
        case AB_POP: nav_pop_stash(); break;
        case AB_TERMINAL: cmd_open_shell(); break;
        case AB_EXPLORER: cmd_show_in_explorer(); break;
        case AB_EDITOR: cmd_open_editor(); break;
        case AB_PR: cmd_create_pr(); break;
        case AB_CANCEL: sync_cancel(); break;
        default: break;
    }
}

bool actionbar_dev_open(const char* name) {
    if (strcmp(name, "sync-menu")) return false;
    s_force_menu_request = true;
    return true;
}
