// The status bar (chrome.h): repository path, branch -> upstream, ahead / behind, last fetch, operation in progress,
// the running task with its progress, and the git / gh state (missing / not signed in highlighted).
#include "app/app.h"
#include "app/chrome.h"
#include "app/dev_script.h"
#include "app/icons.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include "app/widgets.h"
#include "gh/gh.h"
#include "git/git.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

f32 statusbar_height() { return theme_statusbar_height(); }
static f32 status_font() { return floorf(theme_font_size(0.93f) * ImGui::GetStyle().FontScaleMain * theme_scale()); }

namespace {
struct SbCursor {
    ImDrawList* dl;
    f32 x, y, h, fs, right;
};
}  // namespace

// The end of `text` that fits max_w with a leading "…" (paths: the repository folder stays visible).
static const char* tail_fit(const char* text, f32 fs, f32 max_w, char* buf, u32 cap) {
    if (g_fonts.regular->CalcTextSizeA(fs, FLT_MAX, 0.0f, text).x <= max_w) return text;
    const char* p = text;
    const char* end = text + strlen(text);
    char tmp[1100];
    while (p < end) {
        snprintf(tmp, sizeof(tmp), "\xE2\x80\xA6%s", p);
        if (g_fonts.regular->CalcTextSizeA(fs, FLT_MAX, 0.0f, tmp).x <= max_w) break;
        ++p;
        while (p < end && ((u8)*p & 0xC0) == 0x80) ++p;     // whole UTF-8 sequences
    }
    snprintf(buf, cap, "\xE2\x80\xA6%s", p);
    return buf;
}

// One segment: optional icon + text; clickable when id is set. Returns true when clicked.
static bool segment(SbCursor* c, const char* id, u8 icon, const char* text, ImU32 col, const char* tip) {
    if (!text || !text[0]) return false;
    const f32 is = ui_px(11), pad = ui_px(6);
    const f32 tw = g_fonts.regular->CalcTextSizeA(c->fs, FLT_MAX, 0.0f, text).x;
    const f32 w = floorf(pad * 2.0f + (icon != 0xFF ? is + ui_px(4) : 0.0f) + tw);
    if (c->x + w > c->right) return false;
    bool pressed = false, hov = false;
    if (id) {
        ImGui::SetCursorScreenPos(ImVec2(c->x, c->y));
        dev_item_label(text);
        pressed = ImGui::InvisibleButton(id, ImVec2(w, c->h));
        hov = ImGui::IsItemHovered();
        if (hov) {
            c->dl->AddRectFilled(ImVec2(c->x, c->y), ImVec2(c->x + w, c->y + c->h), ui_col(theme_mix(g_pal.page, g_pal.on_surface, 0.08f)));
            if (tip) ImGui::SetTooltip("%s", tip);
        }
    }
    f32 x = c->x + pad;
    if (icon != 0xFF) {
        icon_draw(c->dl, icon, ImVec2(floorf(x + is * 0.5f), floorf(c->y + c->h * 0.5f)), is, col);
        x += is + ui_px(4);
    }
    c->dl->AddText(g_fonts.regular, c->fs, ImVec2(x, floorf(c->y + (c->h - c->fs) * 0.5f)), col, text);
    c->x += w;
    return pressed;
}

static void divider(SbCursor* c) {
    c->dl->AddRectFilled(ImVec2(c->x, c->y + ui_px(4)), ImVec2(c->x + 1.0f, c->y + c->h - ui_px(4)), ui_col(g_pal.outline_variant));
    c->x += 1.0f;
}

u8 statusbar_draw(const SbState* st, ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(a, ImVec2(a.x + size.x, a.y + size.y), ui_col(g_pal.page));
    dl->AddRectFilled(a, ImVec2(a.x + size.x, a.y + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    const f32 fs = status_font();
    const ImU32 dim = ui_col(g_pal.on_surface_variant), fg = ui_col(g_pal.on_surface);
    const ImU32 warn = ui_col(g_pal.warn), err = ui_col(g_pal.error);
    u8 click = SB_NONE;
    ImGui::PushID("##statusbar");

    // Right side first (git / gh / task), measured, then the left side gets the rest.
    const f32 pad = ui_px(6), is = ui_px(11);
    auto seg_w = [&](const char* t, bool icon) {
        return t && t[0] ? floorf(pad * 2.0f + (icon ? is + ui_px(4) : 0.0f) + g_fonts.regular->CalcTextSizeA(fs, FLT_MAX, 0.0f, t).x) : 0.0f;
    };
    char task[300] = {};
    if (st->task && st->task[0]) {
        if (st->task_more) snprintf(task, sizeof(task), "%s  (+%u)", st->task, st->task_more);
        else snprintf(task, sizeof(task), "%s", st->task);
    }
    const f32 bar_w = task[0] ? ui_px(60) : 0.0f;
    const f32 right_w = seg_w(task, false) + bar_w + seg_w(st->git, false) + seg_w(st->gh, true) + 3.0f;
    SbCursor r = { dl, fmaxf(a.x + size.x - right_w - ui_px(4), a.x + size.x * 0.4f), a.y + 1.0f, size.y - 1.0f, fs, a.x + size.x };
    const f32 right_x0 = r.x;
    if (task[0]) {
        // A small progress bar before the task text.
        const f32 by = floorf(r.y + r.h * 0.5f - ui_px(2)), bx = r.x + ui_px(6), bw = bar_w - ui_px(8);
        dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + ui_px(4)), ui_col(g_pal.container_highest), ui_px(2));
        if (st->task_fraction >= 0.0f) {
            dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw * fminf(st->task_fraction, 1.0f), by + ui_px(4)), ui_col(g_pal.primary), ui_px(2));
        } else {
            const f32 t = (f32)fmod(ImGui::GetTime() * 0.8, 1.0), seg = bw * 0.35f, x0 = bx - seg + (bw + seg) * t;
            dl->AddRectFilled(ImVec2(fmaxf(x0, bx), by), ImVec2(fminf(x0 + seg, bx + bw), by + ui_px(4)), ui_col(g_pal.primary), ui_px(2));
        }
        r.x += bar_w;
        if (segment(&r, "##task", 0xFF, task, fg, nullptr)) click = SB_TASK;
        divider(&r);
    }
    if (segment(&r, "##git", 0xFF, st->git, st->git_bad ? err : dim, st->git_bad ? "git was not found: set its path in Options" : nullptr)) click = SB_GIT;
    divider(&r);
    if (segment(&r, "##gh", ICONX_USER, st->gh, st->gh_bad ? warn : dim, st->gh_bad ? "Click to set up the GitHub CLI" : nullptr)) click = SB_GH;

    // Left side.
    SbCursor l = { dl, a.x + ui_px(2), a.y + 1.0f, size.y - 1.0f, fs, right_x0 - ui_px(4) };
    if (st->path) {
        char path[1100], tip[1200];
        snprintf(tip, sizeof(tip), "%s\nClick: show in Explorer", st->path);
        const char* shown = tail_fit(st->path, fs, fmaxf((l.right - l.x) * 0.38f, ui_px(80)), path, sizeof(path));
        if (segment(&l, "##path", ICON_FOLDER, shown, dim, tip)) click = SB_PATH;
        divider(&l);
        char branch[600] = {};
        if (!st->branch[0]) branch[0] = 0;
        else if (st->upstream && st->upstream[0]) snprintf(branch, sizeof(branch), "%s \xE2\x86\x92 %s", st->branch, st->upstream);
        else snprintf(branch, sizeof(branch), "%s  (no upstream)", st->branch);
        if (branch[0] && segment(&l, "##branch", ICON_BRANCH, branch, fg, "Go to branches (Ctrl+B)")) click = SB_BRANCH;
        if (st->has_ab && (st->ahead || st->behind)) {
            char ab[64];
            if (st->ahead && st->behind) snprintf(ab, sizeof(ab), "\xE2\x86\x91%u \xE2\x86\x93%u", st->ahead, st->behind);
            else if (st->ahead) snprintf(ab, sizeof(ab), "\xE2\x86\x91%u", st->ahead);
            else snprintf(ab, sizeof(ab), "\xE2\x86\x93%u", st->behind);
            segment(&l, nullptr, 0xFF, ab, ui_col(g_pal.primary), nullptr);
        }
        if (st->op && st->op[0]) {
            divider(&l);
            segment(&l, nullptr, ICON_WARN, st->op, warn, nullptr);
        }
        if (st->fetched && st->fetched[0]) {
            divider(&l);
            segment(&l, nullptr, 0xFF, st->fetched, dim, nullptr);
        }
    } else {
        segment(&l, nullptr, 0xFF, "No repository", dim, nullptr);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(size);
    return click;
}

// ---- real -------------------------------------------------------------------------------------------------------------

void statusbar_real(ImVec2 size) {
    SbState st = {};
    const RepoSnap* s = app_has_repo() && repo_state() == REPO_READY ? repo_snap() : nullptr;
    char branch[300] = {}, upstream[300] = {}, fetched[96] = {}, op[96] = {}, git[64], gh[300], sha[16], ago[64];
    st.path = app_repo_path();
    if (st.path) {
        if (!s) branch[0] = 0;             // opening / missing: no branch segment
        else if (s->status.detached) snprintf(branch, sizeof(branch), "detached at %s", repo_head_short(s, sha, sizeof(sha)));
        else if (s->status.initial) snprintf(branch, sizeof(branch), "%s (no commits yet)", repo_branch_name(s));
        else snprintf(branch, sizeof(branch), "%s", repo_branch_name(s));
        if (s) {
            snprintf(upstream, sizeof(upstream), "%s", git_status_str(&s->status, s->status.upstream));
            st.has_ab = s->status.has_ab;
            st.ahead = s->status.ahead;
            st.behind = s->status.behind;
            if (s->remotes.remotes.count) snprintf(fetched, sizeof(fetched), "fetched %s", ui_time_ago(s->last_fetched, ago, sizeof(ago)));
            static const char* const ops[] = { "", "MERGING", "REBASING", "APPLYING PATCHES", "CHERRY-PICKING", "REVERTING" };
            if (s->state.op && s->state.op < ARRAY_COUNT(ops)) {
                if (s->state.total) snprintf(op, sizeof(op), "%s %u/%u", ops[s->state.op], s->state.step, s->state.total);
                else snprintf(op, sizeof(op), "%s", ops[s->state.op]);
            } else if (s->state.bisecting) {
                snprintf(op, sizeof(op), "BISECTING");
            } else if (s->status.conflicted) {
                snprintf(op, sizeof(op), "%u CONFLICTED", s->status.conflicted);
            }
        }
    }
    st.branch = branch;
    st.upstream = upstream;
    st.fetched = fetched;
    st.op = op;
    // The running tasks: the first write task (else the first one), "+N" for the rest.
    TaskInfo infos[16];
    const u32 n = tasks_list(infos, ARRAY_COUNT(infos));
    char task[300] = {};
    i32 pick = -1;
    u32 running = 0;
    for (u32 i = 0; i < n; ++i) {
        if (infos[i].state != TASK_RUNNING && infos[i].state != TASK_QUEUED) continue;
        ++running;
        if (pick < 0 || (infos[i].kind == TASK_WRITE && infos[pick].kind != TASK_WRITE)) pick = (i32)i;
    }
    if (pick >= 0) {
        const TaskInfo& t = infos[pick];
        snprintf(task, sizeof(task), "%s%s%s", t.label, t.text[0] ? ": " : "", t.text);
        st.task_fraction = t.fraction;
        st.task_more = running - 1;
    }
    st.task = task;
    if (g_git.ok) snprintf(git, sizeof(git), "git %u.%u.%u", g_git.version[0], g_git.version[1], g_git.version[2]);
    else snprintf(git, sizeof(git), "git missing");
    st.git = git;
    st.git_bad = !g_git.ok;
    st.gh = github_status_text(gh, sizeof(gh), &st.gh_bad);
    switch (statusbar_draw(&st, size)) {
        case SB_PATH: cmd_show_in_explorer(); break;
        case SB_BRANCH: cmd_show_branch_list(); break;
        case SB_GIT: cmd_options(); break;
        case SB_GH:
            if (!g_gh.ok) app_open_url("https://cli.github.com/");
            else if (st.gh_bad) github_sign_in_open(nullptr);
            break;
        default: break;
    }
}
