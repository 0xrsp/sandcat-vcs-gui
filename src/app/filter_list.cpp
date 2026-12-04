#include "app/filter_list.h"
#include "app/dev_script.h"
#include "app/widgets.h"
#include <ctype.h>
#include <math.h>
#include <string.h>

void filter_list_reset(FilterListState* st) {
    st->filter[0] = 0;
    st->cursor = -1;
    st->focus_filter = true;
    st->menu_item = -1;
}

void filter_list_free(FilterListState* st) { vec_free(&st->rows); }

bool filter_list_begin_popup(const char* id, ImVec2 pos) {
    ImGui::SetNextWindowPos(pos);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(10), ui_px(10)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(8), ui_px(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui_px(6));
    ImGui::PushStyleColor(ImGuiCol_Border, theme_is_dark() ? g_pal.outline : g_pal.outline_variant);
    const bool open = ImGui::BeginPopup(id);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    return open;
}

void filter_list_end_popup() { ImGui::EndPopup(); }

// Case-insensitive (ASCII) substring search.
static const char* ci_find(const char* hay, const char* needle) {
    if (!needle[0]) return hay;
    for (const char* h = hay; *h; ++h) {
        const char *a = h, *b = needle;
        while (*a && *b && tolower((u8)*a) == tolower((u8)*b)) { ++a; ++b; }
        if (!*b) return h;
    }
    return nullptr;
}

static bool is_item(const FilterListState* st, i32 row) {
    return row >= 0 && row < (i32)st->rows.count && !(st->rows.data[row] & FILTER_LIST_SECTION);
}

static i32 step_item(const FilterListState* st, i32 from, i32 dir) {
    for (i32 r = from + dir; r >= 0 && r < (i32)st->rows.count; r += dir)
        if (is_item(st, r)) return r;
    return from;
}

i32 filter_list_draw(const char* id, FilterListState* st, const FilterListDesc* d, f32 width) {
    ImGui::PushID(id);
    i32 chosen = -1;

    if (st->focus_filter) {
        ImGui::SetKeyboardFocusHere();
        st->focus_filter = false;
    }
    ImGui::SetNextItemWidth(d->filter_width > 0.0f ? d->filter_width : width);
    const bool edited = ImGui::InputTextWithHint("##filter", d->hint ? d->hint : "Filter", st->filter, sizeof(st->filter));

    // Visible rows: section headers + matching items.
    st->rows.count = 0;
    u32 last_section = 0xFFFFFFFFu, last_any = 0xFFFFFFFFu, headers_all = 0;
    auto named = [d](u32 sec) { return sec < d->section_count && d->sections[sec] && d->sections[sec][0]; };
    for (u32 i = 0; i < d->count; ++i) {
        FilterListItem it = {};
        d->get(d->user, i, &it);
        if (it.section != last_any) {           // headers of the unfiltered list (popup height)
            last_any = it.section;
            headers_all += named(it.section);
        }
        if (!ci_find(it.label ? it.label : "", st->filter)) continue;
        if (it.section != last_section) {
            last_section = it.section;
            if (named(it.section)) vec_push(&st->rows, FILTER_LIST_SECTION | it.section);
        }
        vec_push(&st->rows, i);
    }
    if (edited || !is_item(st, st->cursor)) st->cursor = step_item(st, -1, 1);
    if (!is_item(st, st->cursor)) st->cursor = -1;

    const f32 rh = floorf(ImGui::GetTextLineHeight() + ui_px(12));
    const u32 all_rows = d->count + headers_all;        // unfiltered: the popup keeps its size while typing
    const f32 fit = (f32)(all_rows < 3 ? 3 : all_rows > 12 ? 12 : all_rows);
    const f32 list_h = d->list_height > 0.0f ? d->list_height : rh * fit;
    bool scroll_to_cursor = false;
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) { st->cursor = step_item(st, st->cursor, 1); scroll_to_cursor = true; }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) { st->cursor = step_item(st, st->cursor, -1); scroll_to_cursor = true; }
        const i32 page = (i32)(list_h / rh) - 1;
        for (i32 k = 0; k < page; ++k) {
            if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) st->cursor = step_item(st, st->cursor, 1), scroll_to_cursor = true;
            if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) st->cursor = step_item(st, st->cursor, -1), scroll_to_cursor = true;
        }
        if ((ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) && is_item(st, st->cursor))
            chosen = (i32)st->rows.data[st->cursor];
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##list", ImVec2(width, list_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 w = ImGui::GetContentRegionAvail().x, pad = ui_px(10), is = ui_px(14);
    if (scroll_to_cursor && st->cursor >= 0) {
        const f32 top = rh * (f32)st->cursor, sy = ImGui::GetScrollY(), vh = ImGui::GetWindowHeight();
        if (top < sy) ImGui::SetScrollY(top);
        else if (top + rh > sy + vh) ImGui::SetScrollY(top + rh - vh);
    }
    if (!st->rows.count) {
        const char* t = d->empty_text ? d->empty_text : "Nothing matches the filter.";
        const ImVec2 ts = ImGui::CalcTextSize(t);
        const ImVec2 wp = ImGui::GetWindowPos();
        dl->AddText(ImVec2(floorf(wp.x + (w - ts.x) * 0.5f), floorf(wp.y + ui_px(20))), ui_col(g_pal.on_surface_variant), t);
    }
    ImGuiListClipper clip;
    clip.Begin((int)st->rows.count, rh);
    while (clip.Step()) {
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
            const u32 v = st->rows.data[r];
            const ImVec2 a = ImGui::GetCursorScreenPos();
            if (v & FILTER_LIST_SECTION) {
                ImGui::Dummy(ImVec2(w, rh));
                ImGui::PushFont(g_fonts.medium, theme_font_size(0.85f));
                const char* title = d->sections[v & ~FILTER_LIST_SECTION];
                dl->AddText(ImVec2(a.x + pad, floorf(a.y + rh - ImGui::GetTextLineHeight() - ui_px(4))), ui_col(g_pal.on_surface_variant), title);
                ImGui::PopFont();
                continue;
            }
            FilterListItem it = {};
            d->get(d->user, v, &it);
            ImGui::PushID(r);
            dev_item_label(it.label);
            if (ImGui::InvisibleButton("##item", ImVec2(w, rh))) chosen = (i32)v;
            if (ImGui::IsItemHovered() && ImGui::GetIO().MouseDelta.x * ImGui::GetIO().MouseDelta.x + ImGui::GetIO().MouseDelta.y * ImGui::GetIO().MouseDelta.y > 0.0f)
                st->cursor = r;
            if (d->menu && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                st->menu_item = (i32)v;
                st->cursor = r;
                ImGui::OpenPopup("##item_menu", ImGuiPopupFlags_NoReopen);
            }
            ImGui::PopID();
            if (st->cursor == r) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(g_pal.secondary_container), ui_px(4));
            const f32 cy = floorf(a.y + rh * 0.5f);
            if (it.current) ui_icon(dl, ICON_CHECK, ImVec2(floorf(a.x + pad + is * 0.5f), cy), is, ui_col(g_pal.primary));
            else ui_icon(dl, it.icon, ImVec2(floorf(a.x + pad + is * 0.5f), cy), is, ui_col(g_pal.on_surface_variant));
            const f32 tx = a.x + pad + is + ui_px(10), ty = floorf(a.y + (rh - ImGui::GetTextLineHeight()) * 0.5f);
            f32 detail_w = 0.0f;
            if (it.detail && it.detail[0]) {
                detail_w = fminf(ImGui::CalcTextSize(it.detail).x, w * 0.4f);
                ui_text_ellipsis(dl, ImVec2(floorf(a.x + w - pad - detail_w), ty), detail_w + 1.0f, it.detail, ui_col(g_pal.on_surface_variant));
                detail_w += ui_px(12);
            }
            const char* label = it.label ? it.label : "";
            const char* hit = st->filter[0] ? ci_find(label, st->filter) : nullptr;
            if (hit) {      // the matched part gets a tint behind it
                const f32 x0 = ImGui::CalcTextSize(label, hit).x, x1 = ImGui::CalcTextSize(label, hit + strlen(st->filter)).x;
                const f32 lim = a.x + w - pad - detail_w;
                if (tx + x0 < lim)
                    dl->AddRectFilled(ImVec2(tx + x0, ty), ImVec2(fminf(tx + x1, lim), ty + ImGui::GetTextLineHeight()),
                                      theme_mix_u32(g_pal.card, g_pal.warn, theme_is_dark() ? 0.35f : 0.28f), ui_px(2));
            }
            ImGui::PushFont(it.current ? g_fonts.medium : g_fonts.regular, 0.0f);
            ui_text_ellipsis(dl, ImVec2(tx, ty), a.x + w - pad - detail_w - tx, label, ui_col(g_pal.on_surface));
            ImGui::PopFont();
        }
    }
    clip.End();
    // The context menu lives in the list child, opened under the row's ID: open it by the same path here.
    if (d->menu && st->menu_item >= 0 && (u32)st->menu_item < d->count) {
        bool open = false;
        for (u32 r = 0; r < st->rows.count && !open; ++r) {
            if (st->rows.data[r] != (u32)st->menu_item) continue;
            ImGui::PushID((int)r);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(8), ui_px(8)));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(8), ui_px(6)));
            if (ImGui::BeginPopup("##item_menu")) {
                open = true;
                d->menu(d->user, (u32)st->menu_item);
                ImGui::EndPopup();
            }
            ImGui::PopStyleVar(2);
            ImGui::PopID();
        }
        if (!open) st->menu_item = -1;
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return chosen;
}
