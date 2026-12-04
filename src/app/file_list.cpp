#include "app/file_list.h"
#include "app/dev_script.h"
#include "app/widgets.h"
#include "imgui_internal.h"
#include <math.h>
#include <stdio.h>

static_assert(BADGE_MODIFIED == 0 && BADGE_CONFLICTED == 7, "badges 0..7 follow DiffFileStatus (git/diff.h)");

f32 file_list_row_height() { return theme_row_height(); }

static f32 check_size() { return ui_px(13); }
static f32 badge_size() { return ui_px(12); }

static void header_row(const FileListDesc* d, FileListResult* r, f32 w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 h = theme_header_height(), pad = theme_section_pad(), box = check_size();
    if (ImGui::InvisibleButton("##header", ImVec2(w, h)) && d->count) r->header_toggled = true;
    const bool hov = ImGui::IsItemHovered() && d->count;
    ui_draw_check(dl, ImVec2(a.x + pad, floorf(a.y + (h - box) * 0.5f)), box, d->header_check, hov);
    char text[64];
    snprintf(text, sizeof(text), "%u changed file%s", d->count, d->count == 1 ? "" : "s");
    dl->AddText(ImVec2(a.x + pad + box + ui_px(6), floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f)),
                ui_col(g_pal.on_surface_variant), text);
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(ImGuiCol_Border));
}

static bool multi(const FileListDesc* d) { return d->is_marked && d->mark; }

static void mark_range(const FileListDesc* d, u8 op, i32 a, i32 b) {
    if (!multi(d) || a < 0 || b < 0) return;
    if (a > b) { const i32 t = a; a = b; b = t; }
    if (b >= (i32)d->count) b = (i32)d->count - 1;
    if (a <= b) d->mark(d->user, op, (u32)a, (u32)b);
}

// Moves the selection with the keyboard while the list has the focus. True when it moved.
static bool keyboard(const FileListDesc* d, FileListState* st, FileListResult* r, f32 page_rows) {
    if (!d->count) return false;
    const i32 last = (i32)d->count - 1;
    i32 sel = st->selected;
    const ImGuiIO& io = ImGui::GetIO();
    if (multi(d) && io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_A, false) && !io.WantTextInput) {
        mark_range(d, FLM_ONLY, 0, last);
        st->anchor = 0;
    }
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt; };
    if (key(ImGuiKey_DownArrow)) sel = sel < 0 ? 0 : sel + 1;
    if (key(ImGuiKey_UpArrow)) sel = sel < 0 ? 0 : sel - 1;
    if (key(ImGuiKey_PageDown)) sel += (i32)page_rows;
    if (key(ImGuiKey_PageUp)) sel -= (i32)page_rows;
    if (key(ImGuiKey_Home)) sel = 0;
    if (key(ImGuiKey_End)) sel = last;
    if (sel > last) sel = last;
    if (sel < 0) sel = 0;
    if (st->selected >= 0 && d->checkboxes && ImGui::IsKeyPressed(ImGuiKey_Space, false)) r->toggled = st->selected;
    if (st->selected >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
        r->activated = st->selected;
    if (sel == st->selected) return false;
    st->selected = sel;
    r->selection_changed = true;
    if (io.KeyShift && st->anchor >= 0) {
        mark_range(d, FLM_ONLY, st->anchor, sel);
    } else {
        mark_range(d, FLM_ONLY, sel, sel);
        st->anchor = sel;
    }
    return true;
}

FileListResult file_list_draw(const char* id, const FileListDesc* d, FileListState* st, ImVec2 size) {
    FileListResult r = { false, -1, false, -1 };
    ImGui::PushID(id);
    if (st->selected >= (i32)d->count) st->selected = d->count ? (i32)d->count - 1 : -1;
    f32 header_h = 0.0f;
    if (d->header && d->checkboxes) {
        const f32 y0 = ImGui::GetCursorScreenPos().y;
        header_row(d, &r, size.x);
        header_h = ImGui::GetCursorScreenPos().y - y0;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::BeginChild("##rows", ImVec2(size.x, fmaxf(size.y - header_h, 1.0f)), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    const f32 rh = file_list_row_height(), pad = theme_section_pad(), box = check_size(), bs = badge_size();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 w = ImGui::GetContentRegionAvail().x;
    const f32 view_h = ImGui::GetWindowHeight();
    st->focused = ImGui::IsWindowFocused();

    if (!d->count && d->empty_text) {
        const ImVec2 ts = ImGui::CalcTextSize(d->empty_text);
        const ImVec2 wp = ImGui::GetWindowPos();
        dl->AddText(ImVec2(floorf(wp.x + (w - ts.x) * 0.5f), floorf(wp.y + ui_px(12))), ui_col(g_pal.on_surface_variant), d->empty_text);
    }
    if (st->focused && keyboard(d, st, &r, fmaxf(1.0f, floorf(view_h / rh) - 1.0f))) st->scroll_to_selected = true;
    const bool scroll = st->scroll_to_selected && st->selected >= 0;
    st->scroll_to_selected = false;

    i32 open_menu = -1;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImGuiListClipper clip;
    clip.Begin((int)d->count, rh);
    if (scroll) clip.IncludeItemByIndex(st->selected);
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            FileListItem it = {};
            d->get(d->user, (u32)i, &it);
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::PushID(i);
            dev_item_label(it.path);
            const bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, rh), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool hov = ImGui::IsItemHovered();
            const bool right = clicked && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
            if (scroll && i == st->selected) ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
            ImGui::PopID();
            const ImVec2 box_a(a.x + pad, floorf(a.y + (rh - box) * 0.5f));
            const bool on_box = d->checkboxes && hov && mouse.x >= box_a.x - ui_px(4) && mouse.x < box_a.x + box + ui_px(3);
            if (clicked) {
                if (on_box && !right) {
                    r.toggled = i;
                } else {
                    const ImGuiIO& io = ImGui::GetIO();
                    if (right) {
                        if (multi(d) && !d->is_marked(d->user, (u32)i)) { mark_range(d, FLM_ONLY, i, i); st->anchor = i; }
                    } else if (io.KeyShift && st->anchor >= 0) {
                        mark_range(d, FLM_ONLY, st->anchor, i);
                    } else if (io.KeyCtrl) {
                        mark_range(d, FLM_TOGGLE, i, i);
                        st->anchor = i;
                    } else {
                        mark_range(d, FLM_ONLY, i, i);
                        st->anchor = i;
                    }
                    if (st->selected != i) { st->selected = i; r.selection_changed = true; }
                    if (right && d->context_menu) open_menu = i;
                }
            }
            if (hov && !right && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !on_box) r.activated = i;

            const bool sel = st->selected == i, accent = sel && st->focused;
            const bool marked = !sel && multi(d) && d->is_marked(d->user, (u32)i);
            if (sel) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(accent ? g_pal.primary : g_pal.secondary_container));
            else if (marked) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(st->focused ? theme_mix(g_pal.card, g_pal.primary, 0.35f) : g_pal.secondary_container));
            else if (hov) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.05f)));
            if (d->checkboxes) ui_draw_check(dl, box_a, box, it.check, on_box);
            const ImU32 name_col = ui_col(accent ? g_pal.on_primary : g_pal.on_surface);
            const ImU32 dir_col = accent ? theme_mix_u32(g_pal.on_primary, g_pal.primary, 0.3f) : ui_col(g_pal.on_surface_variant);
            const f32 tx = a.x + pad + (d->checkboxes ? box + ui_px(6) : 0.0f);
            const f32 bx = a.x + w - pad - bs;
            ui_path_text(dl, ImVec2(tx, floorf(a.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)), bx - ui_px(6) - tx,
                         it.path ? it.path : "", dir_col, name_col);
            ui_status_badge(dl, ImVec2(bx, floorf(a.y + (rh - bs) * 0.5f)), bs, it.badge);
            if (hov && !on_box && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                if (it.old_path) ImGui::SetTooltip("%s\n%s from %s", it.path, ui_badge_name(it.badge), it.old_path);
                else ImGui::SetTooltip("%s\n%s", it.path, ui_badge_name(it.badge));
            }
        }
    }
    clip.End();

    if (open_menu >= 0) {
        st->menu_row = open_menu;
        ImGui::OpenPopup("##ctx");
    }
    if (d->context_menu && ImGui::BeginPopup("##ctx")) {
        if (st->menu_row >= 0 && st->menu_row < (i32)d->count) d->context_menu(d->user, (u32)st->menu_row);
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return r;
}
