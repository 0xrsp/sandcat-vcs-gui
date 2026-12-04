// The navigation pane widget (nav.h): filter, collapsible sections, virtual rows, context menus, keyboard.
#include "app/nav.h"
#include "app/dev_script.h"
#include "app/icons.h"
#include "app/settings.h"
#include "core/vec.h"
#include "imgui_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
struct NavRowRef {
    u8 section;
    bool header;
    u32 row;                    // NAV_HINT_ROW: the section's empty hint
};
}  // namespace
static const u32 NAV_HINT_ROW = ~0u;

static char s_filter[256];
static u8 s_scope = NAV_SECTION_COUNT;
static bool s_focus_filter;
static i32 s_scroll_to_section = -1;
static bool s_scroll_to_cursor;
static bool s_has_cursor;
static u8 s_cursor_sec;
static char s_cursor_key[512];
static Vec<NavRowRef> s_rows;
static Vec<u64> s_closed_groups;        // collapsed group rows: hash of section + key
static u8 s_menu_sec, s_add_sec;
static char s_menu_key[512];
static bool s_menu_request, s_add_request;
static ImVec2 s_add_pos;                // under the "+" that opened the add popup
static bool s_menu_dev;                 // opened by nav_dev_menu: placed at its row (scripts have no mouse)
static ImVec2 s_menu_anchor;
static NavSectionDesc* s_last;
static u32 s_last_count;

static const char* const SECTION_NAMES[NAV_SECTION_COUNT] = { "repos", "branches", "remotes", "tags", "stashes" };

void nav_focus(u8 section) {
    if (section >= NAV_SECTION_COUNT) return;
    s_scope = section;
    s_filter[0] = 0;
    s_focus_filter = true;
    s_scroll_to_section = section;
    g_settings.nav_collapsed &= ~(1u << section);
    settings_dirty();
}
u8 nav_scope() { return s_scope; }
const char* nav_filter() { return s_filter; }

static bool matches(const char* label, const char* filter) {
    if (!filter[0]) return true;
    const size_t n = strlen(filter);
    for (const char* p = label; *p; ++p)
        if (!_strnicmp(p, filter, n)) return true;
    return false;
}

static const char* item_key(const NavItem& it) { return it.key ? it.key : it.label ? it.label : ""; }
static u64 group_hash(u8 section, const char* key) { return ((u64)section << 56) ^ ImHashStr(key); }
static bool group_closed(u8 section, const char* key) {
    const u64 h = group_hash(section, key);
    for (u32 i = 0; i < s_closed_groups.count; ++i)
        if (s_closed_groups.data[i] == h) return true;
    return false;
}
static void group_toggle(u8 section, const char* key) {
    const u64 h = group_hash(section, key);
    for (u32 i = 0; i < s_closed_groups.count; ++i)
        if (s_closed_groups.data[i] == h) {
            s_closed_groups.data[i] = s_closed_groups.data[--s_closed_groups.count];
            return;
        }
    vec_push(&s_closed_groups, h);
}
static bool section_closed(u8 s) { return (g_settings.nav_collapsed >> s) & 1u; }

// The visible rows of all sections; counts[s] = the number shown in its header.
static void build_rows(NavSectionDesc* secs, u32 n, u32* counts) {
    s_rows.count = 0;
    const bool filtering = s_filter[0] != 0;
    for (u32 si = 0; si < n; ++si) {
        counts[si] = 0;
        if (s_scope < NAV_SECTION_COUNT && si != s_scope) continue;
        const NavSectionDesc& d = secs[si];
        const u32 header_at = s_rows.count;
        vec_push(&s_rows, NavRowRef{ (u8)si, true, 0 });
        const bool closed = !filtering && section_closed((u8)si);
        i32 group = -1;                 // index of the last group row
        bool group_open = true, group_shown = false, group_match = false;
        for (u32 r = 0; r < d.count; ++r) {
            NavItem it = {};
            d.item(r, &it, false);
            if (it.group) {
                group = (i32)r;
                group_match = matches(it.label ? it.label : "", s_filter);
                group_open = filtering || !group_closed((u8)si, item_key(it));
                group_shown = false;
                if (group_match && !closed) {
                    vec_push(&s_rows, NavRowRef{ (u8)si, false, r });
                    group_shown = true;
                }
                continue;
            }
            const bool child = it.depth > 0 && group >= 0;
            const bool hit = matches(it.label ? it.label : "", s_filter) || (child && group_match);
            if (!hit) continue;
            ++counts[si];
            if (closed) continue;
            if (child && !group_shown) {        // a child matched: show its group above it
                vec_push(&s_rows, NavRowRef{ (u8)si, false, (u32)group });
                group_shown = true;
            }
            if (child && !group_open) continue;
            vec_push(&s_rows, NavRowRef{ (u8)si, false, r });
        }
        if (filtering && !counts[si]) s_rows.count = header_at;     // nothing matches: no header either
        else if (!filtering && !closed && !d.count && d.empty_hint) vec_push(&s_rows, NavRowRef{ (u8)si, false, NAV_HINT_ROW });
    }
}

// The row's position in s_rows that has the cursor, -1 when none is visible.
static i32 cursor_index(NavSectionDesc* secs) {
    if (!s_has_cursor) return -1;
    for (u32 i = 0; i < s_rows.count; ++i) {
        const NavRowRef& r = s_rows.data[i];
        if (r.header || r.row == NAV_HINT_ROW || r.section != s_cursor_sec) continue;
        NavItem it = {};
        secs[r.section].item(r.row, &it, false);
        if (!strcmp(item_key(it), s_cursor_key)) return (i32)i;
    }
    return -1;
}

static void set_cursor(NavSectionDesc* secs, u8 section, u32 row) {
    NavItem it = {};
    secs[section].item(row, &it, false);
    s_has_cursor = true;
    s_cursor_sec = section;
    snprintf(s_cursor_key, sizeof(s_cursor_key), "%s", item_key(it));
}

// First / next item row (not a header, not a group) from index `from` in direction dir.
static i32 next_item(NavSectionDesc* secs, i32 from, i32 dir) {
    for (i32 i = from; i >= 0 && i < (i32)s_rows.count; i += dir) {
        const NavRowRef& r = s_rows.data[i];
        if (r.header || r.row == NAV_HINT_ROW) continue;
        NavItem it = {};
        secs[r.section].item(r.row, &it, false);
        if (!it.group) return i;
    }
    return -1;
}

static void activate(NavSectionDesc* secs, const NavRowRef& r) {
    NavItem it = {};
    secs[r.section].item(r.row, &it, false);
    if (it.group) group_toggle(r.section, item_key(it));
    else if (secs[r.section].activate) secs[r.section].activate(r.row);
}

// Row of `key` in a section (-1 when gone).
static i32 find_key(const NavSectionDesc& d, const char* key) {
    for (u32 r = 0; r < d.count; ++r) {
        NavItem it = {};
        d.item(r, &it, false);
        if (!strcmp(item_key(it), key)) return (i32)r;
    }
    return -1;
}

static void filter_box(NavSectionDesc* secs, u32 n, f32 w) {
    static const char* const hints[NAV_SECTION_COUNT] = { "Filter repositories", "Filter branches", "Filter remote branches",
                                                          "Filter tags", "Filter stashes" };
    // A strip as tall as the other panes' header strips (theme_header_height), the field centered in it.
    const f32 pad = theme_px(5), strip = theme_header_height();
    const ImVec2 strip_a = ImGui::GetCursorScreenPos();
    ImGui::SetCursorPos(ImVec2(pad, floorf((strip - ImGui::GetFrameHeight()) * 0.5f)));
    const bool clear = s_filter[0] || s_scope < NAV_SECTION_COUNT;
    const f32 xw = clear ? ImGui::GetFrameHeight() : 0.0f;
    ImGui::SetNextItemWidth(w - pad * 2.0f - xw);
    if (s_focus_filter) {
        ImGui::SetKeyboardFocusHere();
        s_focus_filter = false;
    }
    char before[256];
    memcpy(before, s_filter, sizeof(before));
    dev_item_label("Filter");
    const bool enter = ImGui::InputTextWithHint("##nav_filter", s_scope < NAV_SECTION_COUNT ? hints[s_scope] : "Filter  (Ctrl+T, Ctrl+B)",
                                                s_filter, sizeof(s_filter), ImGuiInputTextFlags_EnterReturnsTrue);
    const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused();
    if (strcmp(before, s_filter)) {
        s_has_cursor = false;
        u32 counts[NAV_SECTION_COUNT];
        build_rows(secs, n, counts);
        const i32 first = next_item(secs, 0, 1);
        if (first >= 0 && s_filter[0]) set_cursor(secs, s_rows.data[first].section, s_rows.data[first].row);
    }
    if (active && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        s_filter[0] = 0;
        s_scope = NAV_SECTION_COUNT;
        ImGui::ClearActiveID();
    }
    if (enter) {
        const i32 ci = cursor_index(secs);
        const i32 i = ci >= 0 ? ci : next_item(secs, 0, 1);
        if (i >= 0) activate(secs, s_rows.data[i]);
        s_focus_filter = true;      // stay in the filter (Enter, type again)
    }
    if (clear) {
        ImGui::SameLine(0.0f, 0.0f);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const f32 b = ImGui::GetFrameHeight();
        if (ImGui::InvisibleButton("##nav_clear", ImVec2(b, b))) {
            s_filter[0] = 0;
            s_scope = NAV_SECTION_COUNT;
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("Clear the filter (Esc)");
        icon_draw(ImGui::GetWindowDrawList(), ICON_X, ImVec2(floorf(a.x + b * 0.5f), floorf(a.y + b * 0.5f)), ui_px(10),
                  ui_col(hov ? g_pal.on_surface : g_pal.on_surface_variant));
    }
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(strip_a.x, strip_a.y + strip - 1.0f), ImVec2(strip_a.x + w, strip_a.y + strip),
                                              ui_col(g_pal.outline_variant));
    ImGui::SetCursorScreenPos(ImVec2(strip_a.x, strip_a.y + strip));
}

static void draw_header(NavSectionDesc& d, u8 si, u32 count, f32 w, f32 rh) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool filtering = s_filter[0] != 0;
    const bool closed = !filtering && section_closed(si);
    const f32 add_w = d.add ? rh : 0.0f;
    ImGui::PushID(si);
    dev_item_label(d.title);
    if (ImGui::InvisibleButton("##hdr", ImVec2(fmaxf(w - add_w, 1.0f), rh)) && !filtering) {
        g_settings.nav_collapsed ^= 1u << si;
        settings_dirty();
    }
    const bool hov = ImGui::IsItemHovered();
    const ImU32 dim = ui_col(g_pal.on_surface_variant);
    if (hov) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.04f)));
    icon_draw(dl, closed ? ICON_CHEVRON_RIGHT : ICON_CHEVRON_DOWN, ImVec2(floorf(a.x + ui_px(11)), floorf(a.y + rh * 0.5f)), ui_px(9), dim);
    const f32 fs = theme_font_size(0.8f) * ImGui::GetStyle().FontScaleMain * theme_scale();
    const f32 ty = floorf(a.y + (rh - fs) * 0.5f);
    dl->AddText(g_fonts.medium, fs, ImVec2(a.x + ui_px(20), ty), dim, d.title);
    const f32 tw = g_fonts.medium->CalcTextSizeA(fs, FLT_MAX, 0.0f, d.title).x;
    char num[16];
    snprintf(num, sizeof(num), "%u", count);
    const f32 nw = g_fonts.medium->CalcTextSizeA(fs, FLT_MAX, 0.0f, num).x;
    const f32 px = a.x + ui_px(20) + tw + ui_px(6), ph = floorf(fs + ui_px(2));
    dl->AddRectFilled(ImVec2(px, floorf(a.y + (rh - ph) * 0.5f)), ImVec2(px + nw + ui_px(8), floorf(a.y + (rh - ph) * 0.5f) + ph),
                      ui_col(g_pal.container_highest), ph * 0.5f);
    dl->AddText(g_fonts.medium, fs, ImVec2(px + ui_px(4), ty), dim, num);
    if (d.add) {
        ImGui::SameLine(0.0f, 0.0f);
        const ImVec2 b = ImGui::GetCursorScreenPos();
        dev_item_label(d.add_tip);
        if (ImGui::InvisibleButton("##add", ImVec2(add_w, rh))) {
            if (d.add_popup) {
                s_add_sec = si;
                s_add_request = true;
                s_add_pos = ImVec2(b.x, b.y + rh);
            } else {
                d.add();
            }
        }
        const bool ah = ImGui::IsItemHovered();
        if (ah) {
            dl->AddRectFilled(ImVec2(b.x + ui_px(2), b.y + ui_px(2)), ImVec2(b.x + add_w - ui_px(2), b.y + rh - ui_px(2)),
                              ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.10f)), ui_px(3));
            ImGui::SetTooltip("%s", d.add_tip);
        }
        icon_draw(dl, ICON_PLUS, ImVec2(floorf(b.x + add_w * 0.5f), floorf(b.y + rh * 0.5f)), ui_px(12), ah ? ui_col(g_pal.on_surface) : dim);
    }
    ImGui::PopID();
}

static void draw_item(NavSectionDesc* secs, const NavRowRef& r, f32 w, f32 rh, bool focused) {
    NavSectionDesc& d = secs[r.section];
    NavItem it = {};
    d.item(r.row, &it, true);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::PushID(r.section);
    ImGui::PushID((int)r.row);
    dev_item_label(it.label);
    const bool pressed = ImGui::InvisibleButton("##row", ImVec2(w, rh));
    const bool hov = ImGui::IsItemHovered();
    const bool dbl = hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    const bool right = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    ImGui::PopID();
    ImGui::PopID();
    const bool is_cursor = s_has_cursor && s_cursor_sec == r.section && !strcmp(s_cursor_key, item_key(it));
    if (s_menu_dev && s_menu_sec == r.section && !strcmp(s_menu_key, item_key(it))) s_menu_anchor = ImVec2(a.x + w * 0.4f, a.y + rh);
    const bool selected = d.selected == (i32)r.row || is_cursor;
    if (selected) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(focused || d.selected == (i32)r.row ? g_pal.secondary_container : theme_mix(g_pal.card, g_pal.on_surface, 0.07f)));
    else if (hov) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.05f)));
    const ImU32 fg = ui_col(it.dim ? g_pal.on_surface_variant : selected && focused ? g_pal.on_secondary_container : g_pal.on_surface);
    const ImU32 dim = ui_col(g_pal.on_surface_variant);
    const f32 is = theme_icon_size();
    f32 x = a.x + theme_section_pad() + (f32)it.depth * ui_px(14);
    const f32 cy = floorf(a.y + rh * 0.5f);
    if (it.group) {
        const bool closed = !s_filter[0] && group_closed(r.section, item_key(it));
        icon_draw(dl, closed ? ICON_CHEVRON_RIGHT : ICON_CHEVRON_DOWN, ImVec2(floorf(x + ui_px(4)), cy), ui_px(9), dim);
        x += ui_px(12);
    }
    icon_draw(dl, it.current ? ICON_CHECK : it.icon, ImVec2(floorf(x + is * 0.5f), cy), is, it.current ? ui_col(g_pal.primary) : dim);
    x += is + ui_px(7);
    // Right part: detail (dim, small) and badge.
    f32 right_x = a.x + w - ui_px(8);
    const f32 fs = theme_font_size(0.8f) * ImGui::GetStyle().FontScaleMain * theme_scale();
    if (it.detail && it.detail[0]) {
        const f32 dw = g_fonts.regular->CalcTextSizeA(fs, FLT_MAX, 0.0f, it.detail).x;
        if (dw < (right_x - x) * 0.45f) {
            right_x -= dw;
            dl->AddText(g_fonts.regular, fs, ImVec2(right_x, floorf(a.y + (rh - fs) * 0.5f)), dim, it.detail);
            right_x -= ui_px(6);
        }
    }
    if (it.badge && it.badge[0]) {
        const f32 bw = g_fonts.medium->CalcTextSizeA(fs, FLT_MAX, 0.0f, it.badge).x + ui_px(8), bh = floorf(fs + ui_px(3));
        if (bw < (right_x - x) * 0.6f) {
            right_x -= bw;
            const ImVec4 c = it.tone == NAV_TONE_WARN ? g_pal.warn : it.tone == NAV_TONE_DIM ? g_pal.on_surface_variant : g_pal.primary;
            const f32 by = floorf(a.y + (rh - bh) * 0.5f);
            dl->AddRectFilled(ImVec2(right_x, by), ImVec2(right_x + bw, by + bh), theme_mix_u32(g_pal.card, c, 0.18f), bh * 0.5f);
            dl->AddText(g_fonts.medium, fs, ImVec2(right_x + ui_px(4), floorf(a.y + (rh - fs) * 0.5f)), ui_col(c), it.badge);
            right_x -= ui_px(6);
        }
    }
    ImGui::PushFont(it.current || it.group ? g_fonts.medium : g_fonts.regular, 0.0f);
    ui_text_ellipsis(dl, ImVec2(x, floorf(a.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)), fmaxf(right_x - x, 0.0f), it.label ? it.label : "", fg);
    ImGui::PopFont();
    if (hov && it.label && ImGui::CalcTextSize(it.label).x > right_x - x) ImGui::SetTooltip("%s", it.label);

    if (pressed) {
        set_cursor(secs, r.section, r.row);
        if (it.group) group_toggle(r.section, item_key(it));
        else if (d.click) d.click(r.row);
    }
    if (dbl && !it.group && d.activate) d.activate(r.row);
    if (right && d.menu && !it.group) {
        set_cursor(secs, r.section, r.row);
        s_menu_sec = r.section;
        snprintf(s_menu_key, sizeof(s_menu_key), "%s", item_key(it));
        s_menu_request = true;
    } else if (right && d.menu && it.group) {
        s_menu_sec = r.section;
        snprintf(s_menu_key, sizeof(s_menu_key), "%s", item_key(it));
        s_menu_request = true;
    }
}

static void keyboard(NavSectionDesc* secs, bool focused, f32 rh) {
    if (!focused || ImGui::GetTopMostPopupModal()) return;
    const i32 ci = cursor_index(secs);
    i32 to = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) to = next_item(secs, ci >= 0 ? ci + 1 : 0, 1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) to = ci > 0 ? next_item(secs, ci - 1, -1) : -1;
    if (to >= 0) {
        set_cursor(secs, s_rows.data[to].section, s_rows.data[to].row);
        s_scroll_to_cursor = true;
    }
    if (!ImGui::GetIO().WantTextInput && ci >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
        activate(secs, s_rows.data[ci]);
    (void)rh;
}

void nav_draw(const char* id, NavSectionDesc* secs, u32 n) {
    if (n > NAV_SECTION_COUNT) n = NAV_SECTION_COUNT;
    s_last = secs;
    s_last_count = n;
    ImGui::PushID(id);
    const f32 w = ImGui::GetContentRegionAvail().x;
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    filter_box(secs, n, w);
    u32 counts[NAV_SECTION_COUNT];
    build_rows(secs, n, counts);
    keyboard(secs, focused, 0.0f);

    const f32 rh = theme_row_height();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##nav_list", ImVec2(w, fmaxf(ImGui::GetContentRegionAvail().y, 1.0f)), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    const f32 lw = ImGui::GetContentRegionAvail().x;
    if (s_scroll_to_section >= 0) {
        for (u32 i = 0; i < s_rows.count; ++i)
            if (s_rows.data[i].header && s_rows.data[i].section == (u8)s_scroll_to_section) ImGui::SetScrollY((f32)i * rh);
        s_scroll_to_section = -1;
    }
    if (s_scroll_to_cursor) {
        const i32 ci = cursor_index(secs);
        if (ci >= 0) {
            const f32 y = (f32)ci * rh, top = ImGui::GetScrollY(), h = ImGui::GetWindowHeight();
            if (y < top) ImGui::SetScrollY(y);
            else if (y + rh > top + h) ImGui::SetScrollY(y + rh - h);
        }
        s_scroll_to_cursor = false;
    }
    ImGuiListClipper clip;
    clip.Begin((int)s_rows.count, rh);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const NavRowRef r = s_rows.data[i];
            if (r.header) {
                draw_header(secs[r.section], r.section, counts[r.section], lw, rh);
            } else if (r.row == NAV_HINT_ROW) {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImVec2(lw, rh));
                ui_text_ellipsis(ImGui::GetWindowDrawList(), ImVec2(p.x + ui_px(20), floorf(p.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)),
                                 lw - ui_px(24), secs[r.section].empty_hint, ui_col(g_pal.on_surface_variant));
            } else {
                draw_item(secs, r, lw, rh, focused);
            }
        }
    clip.End();
    if (!s_rows.count) ImGui::TextDisabled("  Nothing matches.");

    // Context menu of a row (re-found by key every frame: the list may change under an open menu).
    if (s_menu_request) {
        ImGui::OpenPopup("##nav_menu");
        s_menu_request = false;
    }
    if (s_menu_dev) {
        ImGui::SetNextWindowPos(s_menu_anchor, ImGuiCond_Appearing);
        s_menu_dev = false;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui_px(8), ui_px(4)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_px(6), ui_px(6)));
    if (ImGui::BeginPopup("##nav_menu")) {
        const i32 row = s_menu_sec < n ? find_key(secs[s_menu_sec], s_menu_key) : -1;
        if (row < 0 || !secs[s_menu_sec].menu) ImGui::CloseCurrentPopup();
        else secs[s_menu_sec].menu((u32)row);
        ImGui::EndPopup();
    }
    if (s_add_request) {
        ImGui::OpenPopup("##nav_add");
        s_add_request = false;
    }
    ImGui::SetNextWindowPos(s_add_pos, ImGuiCond_Appearing);
    if (ImGui::BeginPopup("##nav_add")) {
        if (s_add_sec < n && secs[s_add_sec].add_popup) secs[s_add_sec].add_popup();
        else ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopID();
}

// ---- dev ---------------------------------------------------------------------------------------------------------------

bool nav_dev_find(const char* spec, u32* section, u32* row) {
    if (!s_last) return false;
    const char* slash = strchr(spec, '/');
    if (!slash) return false;
    for (u32 si = 0; si < s_last_count; ++si) {
        if (strlen(SECTION_NAMES[si]) != (size_t)(slash - spec) || strncmp(SECTION_NAMES[si], spec, (size_t)(slash - spec))) continue;
        i32 r = -1;
        if (slash[1] == '#') {
            const u32 k = (u32)atoi(slash + 2);
            r = k < s_last[si].count ? (i32)k : -1;
        } else {
            r = find_key(s_last[si], slash + 1);
        }
        if (r < 0) return false;
        *section = si;
        *row = (u32)r;
        return true;
    }
    return false;
}

bool nav_dev_activate(const char* spec) {
    u32 s, r;
    if (!nav_dev_find(spec, &s, &r) || !s_last[s].activate) return false;
    set_cursor(s_last, (u8)s, r);
    s_last[s].activate(r);
    return true;
}

bool nav_dev_click(const char* spec) {
    u32 s, r;
    if (!nav_dev_find(spec, &s, &r)) return false;
    set_cursor(s_last, (u8)s, r);
    if (s_last[s].click) s_last[s].click(r);
    return true;
}

bool nav_dev_menu(const char* spec) {
    u32 s, r;
    if (!nav_dev_find(spec, &s, &r) || !s_last[s].menu) return false;
    NavItem it = {};
    s_last[s].item(r, &it, false);
    s_menu_sec = (u8)s;
    snprintf(s_menu_key, sizeof(s_menu_key), "%s", item_key(it));
    s_menu_request = true;
    s_menu_dev = true;
    return true;
}
