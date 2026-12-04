#include "app/commit_list.h"
#include "app/widgets.h"
#include "imgui_internal.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

f32 commit_list_row_height() { return theme_row_height(); }

const char* commit_list_date(i64 t, char* buf, u32 cap) {
    const __time64_t tt = (__time64_t)t;
    tm lt;
    if (t > 0 && _localtime64_s(&lt, &tt) == 0)
        snprintf(buf, cap, "%04d-%02d-%02d %02d:%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
    else
        snprintf(buf, cap, "-");
    return buf;
}

// Case-insensitive (ASCII) substring search.
static const char* ci_find(const char* hay, const char* needle) {
    if (!needle || !needle[0]) return nullptr;
    for (const char* h = hay; *h; ++h) {
        const char *a = h, *b = needle;
        while (*a && *b && tolower((u8)*a) == tolower((u8)*b)) { ++a; ++b; }
        if (!*b) return h;
    }
    return nullptr;
}

static bool badge_shown(const GitLog* log, const GitCommitRef& r) {
    if (r.kind == GIT_REF_TAG || r.kind == GIT_REF_LOCAL) return true;
    if (r.kind != GIT_REF_REMOTE) return false;
    const char* n = git_log_str(log, r.name);
    const size_t len = strlen(n);
    return !(len >= 5 && !strcmp(n + len - 5, "/HEAD"));
}

f32 commit_list_badges(ImDrawList* dl, const GitLog* log, const GitCommit* c, f32 right, f32 cy, f32 max_w) {
    if (!c->ref_count || max_w < ui_px(30)) return 0.0f;
    ImFont* font = g_fonts.medium;
    const f32 fs = floorf(ImGui::GetFontSize() * 0.85f);
    const f32 h = floorf(fs + ui_px(3)), padx = ui_px(4), gap = ui_px(3), r = ui_px(2), max_one = ui_px(120);
    const f32 y = floorf(cy - h * 0.5f);
    // Right to left in reverse order, so the first decoration (the HEAD branch) ends up leftmost.
    u32 shown = 0, total = 0;
    for (u32 i = 0; i < c->ref_count; ++i)
        if (c->ref_first + i < log->refs.count && badge_shown(log, log->refs.data[c->ref_first + i])) ++total;
    f32 x = right;
    char more[16];
    for (u32 k = c->ref_count; k-- > 0;) {
        if (c->ref_first + k >= log->refs.count) continue;
        const GitCommitRef& ref = log->refs.data[c->ref_first + k];
        if (!badge_shown(log, ref)) continue;
        const char* name = git_log_str(log, ref.name);
        const f32 tw = fminf(font->CalcTextSizeA(fs, FLT_MAX, 0.0f, name).x, max_one);
        const f32 w = floorf(tw + padx * 2.0f);
        const u32 left = total - shown - 1;     // badges still to place after this one
        snprintf(more, sizeof(more), "+%u", left + 1);
        const f32 more_w = left ? floorf(font->CalcTextSizeA(fs, FLT_MAX, 0.0f, more).x + padx * 2.0f) + gap : 0.0f;
        if (right - (x - w) + more_w > max_w) {
            // No room: "+N" for this one and the rest.
            const f32 mw = floorf(font->CalcTextSizeA(fs, FLT_MAX, 0.0f, more).x + padx * 2.0f);
            if (right - (x - mw) <= max_w) {
                if (dl) {
                    dl->AddRectFilled(ImVec2(x - mw, y), ImVec2(x, y + h), theme_mix_u32(g_pal.card, g_pal.on_surface, 0.08f), r);
                    dl->AddText(font, fs, ImVec2(x - mw + padx, floorf(y + (h - fs) * 0.5f)), ui_col(g_pal.on_surface_variant), more);
                }
                x -= mw + gap;
            }
            break;
        }
        ImVec4 fg = g_pal.primary;
        if (ref.kind == GIT_REF_TAG) fg = g_pal.warn;
        else if (ref.kind == GIT_REF_REMOTE) fg = g_pal.on_surface_variant;
        const ImVec2 a(x - w, y), b(x, y + h);
        if (dl) {
            dl->AddRectFilled(a, b, theme_mix_u32(g_pal.card, fg, theme_is_dark() ? 0.22f : 0.12f), r);
            dl->AddRect(a, b, theme_mix_u32(g_pal.card, fg, 0.55f), r, 1.0f);
            dl->PushClipRect(a, ImVec2(b.x - padx + 1.0f, b.y), true);
            const ImU32 tc = ref.kind == GIT_REF_TAG ? theme_mix_u32(fg, g_pal.on_surface, 0.35f) : ui_col(fg);
            dl->AddText(font, fs, ImVec2(a.x + padx, floorf(y + (h - fs) * 0.5f)), tc, name);
            dl->PopClipRect();
        }
        x -= w + gap;
        ++shown;
    }
    return x < right ? right - x - gap : 0.0f;
}

// Moves the selection with the keyboard while the list has the focus. True when it moved.
static bool keyboard(const CommitListDesc* d, CommitListState* st, CommitListResult* r, i32 page_rows) {
    if (!d->count) return false;
    const i32 last = (i32)d->count - 1;
    i32 sel = st->selected;
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt; };
    if (key(ImGuiKey_DownArrow)) sel = sel < 0 ? 0 : sel + 1;
    if (key(ImGuiKey_UpArrow)) {
        if (sel <= 0) r->up_from_top = true;
        sel = sel < 0 ? 0 : sel - 1;
    }
    if (key(ImGuiKey_PageDown)) sel += page_rows;
    if (key(ImGuiKey_PageUp)) sel -= page_rows;
    if (key(ImGuiKey_Home)) sel = 0;
    if (key(ImGuiKey_End)) sel = last;
    if (sel > last) sel = last;
    if (sel < 0) sel = 0;
    if (sel == st->selected) return false;
    st->selected = sel;
    r->selection_changed = true;
    return true;
}

CommitListResult commit_list_draw(const char* id, const CommitListDesc* d, CommitListState* st, ImVec2 size) {
    CommitListResult res = {};
    ImGui::PushID(id);
    if (st->selected >= (i32)d->count) st->selected = d->count ? (i32)d->count - 1 : -1;
    const f32 rh = commit_list_row_height();
    // Scroll requests apply before the child begins, so the frame that shows new rows has the matching offset.
    if (st->scroll_top) ImGui::SetNextWindowScroll(ImVec2(-1.0f, 0.0f));
    else if (st->scroll_rows != 0.0f) ImGui::SetNextWindowScroll(ImVec2(-1.0f, fmaxf(0.0f, st->scroll_y + st->scroll_rows * rh)));
    st->scroll_top = false;
    st->scroll_rows = 0.0f;
    if (st->take_focus) ImGui::SetNextWindowFocus();
    st->take_focus = false;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::BeginChild("##rows", size, ImGuiChildFlags_None, ImGuiWindowFlags_None);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 w = ImGui::GetContentRegionAvail().x, view_h = ImGui::GetWindowHeight();
    const f32 pad = theme_section_pad(), line_h = ImGui::GetTextLineHeight();
    // Right-hand columns: author (dim, cut), compact age ("3d"), unpushed arrow. Fixed widths so they line up.
    const f32 arrow_w = ui_px(14), age_w = floorf(ImGui::CalcTextSize("00mo").x);
    const f32 author_w = w > ui_px(260) ? floorf(fminf(ui_px(110), w * 0.24f)) : 0.0f;
    st->focused = ImGui::IsWindowFocused();

    if (!d->count && d->empty_text) {
        const ImVec2 wp = ImGui::GetWindowPos();
        const f32 wrap = w - ui_px(24);
        const ImVec2 ts = ImGui::CalcTextSize(d->empty_text, nullptr, false, wrap);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(floorf(wp.x + (w - ts.x) * 0.5f), floorf(wp.y + ui_px(12))),
                    ui_col(g_pal.on_surface_variant), d->empty_text, nullptr, wrap);
    }
    if (st->focused && keyboard(d, st, &res, (i32)fmaxf(1.0f, floorf(view_h / rh) - 1.0f))) st->scroll_to_selected = true;
    const bool scroll = st->scroll_to_selected && st->selected >= 0;
    st->scroll_to_selected = false;

    i32 open_menu = -1;
    ImVec2 menu_pos(-1.0f, -1.0f);
    const u32 rows = d->count + (d->loading_more && d->count ? 1u : 0u);
    u32 first_vis = ~0u, last_vis = 0;
    ImGuiListClipper clip;
    clip.Begin((int)rows, rh);
    if (scroll) clip.IncludeItemByIndex(st->selected);
    char ago[64];
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            if ((u32)i >= d->count) {   // "Loading..." row
                ImGui::Dummy(ImVec2(w, rh));
                dl->AddText(ImVec2(a.x + pad, floorf(a.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(g_pal.on_surface_variant),
                            "Loading more commits\xE2\x80\xA6");
                continue;
            }
            if ((u32)i < first_vis) first_vis = (u32)i;
            if ((u32)i > last_vis) last_vis = (u32)i;
            CommitListItem it = {};
            d->get(d->user, (u32)i, &it);
            ImGui::PushID(i);
            const bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, rh), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool hov = ImGui::IsItemHovered();
            if (scroll && i == st->selected) ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
            ImGui::PopID();
            if (st->open_menu_set && st->open_menu == i && d->context_menu) {
                open_menu = i;
                menu_pos = ImVec2(floorf(a.x + w * 0.5f), floorf(a.y + rh * 0.6f));
            }
            if (clicked) {
                if (st->selected != i) {
                    st->selected = i;
                    res.selection_changed = true;
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && d->context_menu) open_menu = i;
            }
            if (!it.commit || !it.log) continue;
            const bool sel = st->selected == i, accent = sel && st->focused;
            if (sel) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(accent ? g_pal.primary : g_pal.secondary_container));
            else if (hov) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.05f)));

            const GitCommit* c = it.commit;
            const ImU32 fg = ui_col(accent ? g_pal.on_primary : g_pal.on_surface);
            const ImU32 dim = accent ? theme_mix_u32(g_pal.on_primary, g_pal.primary, 0.25f) : ui_col(g_pal.on_surface_variant);
            const f32 y1 = floorf(a.y + (rh - line_h) * 0.5f), cy = floorf(a.y + rh * 0.5f);
            // Right to left: unpushed arrow, age, author.
            f32 right = a.x + w - pad;
            bool over_arrow = false;
            if (it.unpushed) {
                const f32 is = ui_px(11);
                ui_icon(dl, ICON_PUSH, ImVec2(floorf(right - is * 0.5f), cy), is, accent ? fg : ui_col(g_pal.primary));
                over_arrow = hov && ImGui::GetIO().MousePos.x >= right - arrow_w;
                if (over_arrow) ImGui::SetTooltip("Not pushed yet");
            }
            right -= arrow_w;
            ui_time_short(c->author_time, ago, sizeof(ago));
            dl->AddText(ImVec2(floorf(right - ImGui::CalcTextSize(ago).x), y1), dim, ago);
            right -= age_w + ui_px(8);
            if (author_w > 0.0f) {
                ui_text_ellipsis(dl, ImVec2(right - author_w, y1), author_w, git_log_str(it.log, c->author_name), dim);
                right -= author_w + ui_px(8);
            }
            // Subject, then the ref badges right after it (the subject is cut first, badges keep up to 45 %).
            const f32 x0 = a.x + pad, avail = right - x0;
            const f32 bw = commit_list_badges(nullptr, it.log, c, right, cy, avail * 0.45f);
            const char* subject = git_log_str(it.log, c->subject);
            const char* shown = subject[0] ? subject : "(no message)";
            const f32 subj_w = fmaxf(avail - (bw > 0.0f ? bw + ui_px(6) : 0.0f), 0.0f);
            if (const char* hit = ci_find(subject, d->highlight)) {
                const f32 hx0 = ImGui::CalcTextSize(subject, hit).x, hx1 = ImGui::CalcTextSize(subject, hit + strlen(d->highlight)).x;
                if (hx0 < subj_w)
                    dl->AddRectFilled(ImVec2(x0 + hx0, y1), ImVec2(x0 + fminf(hx1, subj_w), y1 + line_h),
                                      theme_mix_u32(g_pal.card, g_pal.warn, theme_is_dark() ? 0.35f : 0.28f), ui_px(2));
            }
            const f32 drawn = ui_text_ellipsis(dl, ImVec2(x0, y1), subj_w, shown, fg);
            if (bw > 0.0f) commit_list_badges(dl, it.log, c, x0 + drawn + ui_px(6) + bw, cy, avail * 0.45f);
            if (hov && !over_arrow && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                char date[32];
                ImGui::SetNextWindowSize(ImVec2(fminf(ui_px(520), ImGui::CalcTextSize(subject).x + ui_px(24)), 0.0f));
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(subject);
                ImGui::TextColored(g_pal.on_surface_variant, "%s <%s>, %s", git_log_str(it.log, c->author_name),
                                   git_log_str(it.log, c->author_email), commit_list_date(c->author_time, date, sizeof(date)));
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
    }
    clip.End();
    st->scroll_y = ImGui::GetScrollY();
    st->first_visible = first_vis == ~0u ? 0 : first_vis;
    st->last_visible = last_vis;
    const u32 screen = (u32)(view_h / rh) + 1;
    res.near_end = d->count && last_vis + screen * 2 >= d->count;

    st->open_menu_set = false;
    if (open_menu >= 0) {
        st->menu_row = open_menu;
        ImGui::OpenPopup("##ctx");
        if (menu_pos.x >= 0.0f) ImGui::SetNextWindowPos(menu_pos);
    }
    if (d->context_menu) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(6), ui_px(5)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(6), ui_px(5)));
        if (ImGui::BeginPopup("##ctx")) {
            if (st->menu_row >= 0 && st->menu_row < (i32)d->count) d->context_menu(d->user, (u32)st->menu_row);
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return res;
}
