// The navigation column (nav.h): two panels (repositories; branches & refs) split by a draggable line, each with a
// header strip, its own filter, virtual rows, keyboard; collapsible sections and context menus.
#include "app/nav.h"
#include "app/dev_script.h"
#include "app/icons.h"
#include "app/settings.h"
#include "zc/vec.h"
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
// One panel's state: the sections [first, last) with a filter, keyboard cursor and scroll requests of its own.
struct NavPanelState {
    u8 first, last;
    const char* title;
    const char* hint;           // filter hint when not limited to a section
    char filter[256];
    u8 scope;                   // the section the filter is limited to (NAV_SECTION_COUNT = all of the panel)
    bool focus_filter;
    i32 scroll_to_section;
    bool scroll_to_cursor;
    bool has_cursor;
    u8 cursor_sec;
    char cursor_key[512];
    Vec<NavRowRef> rows;
    u32 counts[NAV_SECTION_COUNT];   // rows shown per section (after filtering)
};
}  // namespace
static const u32 NAV_HINT_ROW = ~0u;
static const u8 NAV_ADD_PANEL = 0xFE;  // s_add_sec: the refs panel's "+" (a menu of its sections' add actions)

static NavPanelState s_panels[NAV_PANEL_COUNT] = {
    { NAV_REPOS, NAV_BRANCHES, "REPOSITORIES", "Filter  (Ctrl+T)", {}, NAV_SECTION_COUNT, false, -1, false, false, 0, {}, {}, {} },
    { NAV_BRANCHES, NAV_SECTION_COUNT, "BRANCHES & REFS", "Filter  (Ctrl+B)", {}, NAV_SECTION_COUNT, false, -1, false, false, 0, {}, {}, {} },
};
static u8 s_active = NAV_PANEL_REPOS;  // the panel focused last (nav_filter)
static Vec<u64> s_closed_groups;        // collapsed group rows: hash of section + key
static u8 s_menu_sec, s_add_sec;
static char s_menu_key[512];
static bool s_menu_request, s_add_request;
static ImVec2 s_add_pos;                // under the "+" that opened the add popup
static bool s_menu_dev;                 // opened by nav_dev_menu: placed at its row (scripts have no mouse)
static ImVec2 s_menu_anchor;
static NavSectionDesc* s_last;
static u32 s_last_count;

static const char* const SECTION_NAMES[NAV_SECTION_COUNT] = { "repos", "branches", "remotes", "tags", "stashes", "worktrees" };

static NavPanelState* panel_of(u8 section) { return &s_panels[section == NAV_REPOS ? NAV_PANEL_REPOS : NAV_PANEL_REFS]; }

void nav_focus(u8 section) {
    if (section >= NAV_SECTION_COUNT) return;
    NavPanelState* p = panel_of(section);
    s_active = (u8)(p - s_panels);
    p->scope = p->last - p->first > 1 ? section : NAV_SECTION_COUNT;
    p->filter[0] = 0;
    p->focus_filter = true;
    p->scroll_to_section = section;
    g_settings.nav_collapsed &= ~(1u << section);
    settings_dirty();
}
u8 nav_scope() { return s_panels[NAV_PANEL_REFS].scope; }
const char* nav_filter() { return s_panels[s_active].filter; }
const char* nav_panel_filter(u8 panel) { return panel < NAV_PANEL_COUNT ? s_panels[panel].filter : ""; }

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
// A panel with one section (repositories) has no section header: the panel header is its title.
static bool has_headers(const NavPanelState* p) { return p->last - p->first > 1; }
static bool section_closed(const NavPanelState* p, u8 s) { return has_headers(p) && ((g_settings.nav_collapsed >> s) & 1u); }

// The panel's visible rows; p->counts[s] = the number shown in the section's header.
static void build_rows(NavPanelState* p, NavSectionDesc* secs, u32 n) {
    p->rows.count = 0;
    const bool filtering = p->filter[0] != 0;
    const bool headers = has_headers(p);
    for (u32 si = p->first; si < p->last && si < n; ++si) {
        p->counts[si] = 0;
        if (p->scope < NAV_SECTION_COUNT && si != p->scope) continue;
        const NavSectionDesc& d = secs[si];
        const u32 header_at = p->rows.count;
        if (headers) vec_push(&p->rows, NavRowRef{ (u8)si, true, 0 });
        const bool closed = !filtering && section_closed(p, (u8)si);
        i32 group = -1;                 // index of the last group row
        bool group_open = true, group_shown = false, group_match = false;
        for (u32 r = 0; r < d.count; ++r) {
            NavItem it = {};
            d.item(r, &it, false);
            if (it.group) {
                group = (i32)r;
                group_match = matches(it.label ? it.label : "", p->filter);
                group_open = filtering || !group_closed((u8)si, item_key(it));
                group_shown = false;
                if (group_match && !closed) {
                    vec_push(&p->rows, NavRowRef{ (u8)si, false, r });
                    group_shown = true;
                }
                continue;
            }
            const bool child = it.depth > 0 && group >= 0;
            const bool hit = matches(it.label ? it.label : "", p->filter) || (child && group_match);
            if (!hit) continue;
            ++p->counts[si];
            if (closed) continue;
            if (child && !group_shown) {        // a child matched: show its group above it
                vec_push(&p->rows, NavRowRef{ (u8)si, false, (u32)group });
                group_shown = true;
            }
            if (child && !group_open) continue;
            vec_push(&p->rows, NavRowRef{ (u8)si, false, r });
        }
        if (filtering && !p->counts[si]) p->rows.count = header_at;     // nothing matches: no header either
        else if (!filtering && !closed && !d.count && d.empty_hint) vec_push(&p->rows, NavRowRef{ (u8)si, false, NAV_HINT_ROW });
    }
}

// The row's position in p->rows that has the cursor, -1 when none is visible.
static i32 cursor_index(const NavPanelState* p, NavSectionDesc* secs) {
    if (!p->has_cursor) return -1;
    for (u32 i = 0; i < p->rows.count; ++i) {
        const NavRowRef& r = p->rows.data[i];
        if (r.header || r.row == NAV_HINT_ROW || r.section != p->cursor_sec) continue;
        NavItem it = {};
        secs[r.section].item(r.row, &it, false);
        if (!strcmp(item_key(it), p->cursor_key)) return (i32)i;
    }
    return -1;
}

static void set_cursor(NavSectionDesc* secs, u8 section, u32 row) {
    NavPanelState* p = panel_of(section);
    NavItem it = {};
    secs[section].item(row, &it, false);
    p->has_cursor = true;
    p->cursor_sec = section;
    snprintf(p->cursor_key, sizeof(p->cursor_key), "%s", item_key(it));
}

// First / next item row (not a header, not a group) from index `from` in direction dir.
static i32 next_item(const NavPanelState* p, NavSectionDesc* secs, i32 from, i32 dir) {
    for (i32 i = from; i >= 0 && i < (i32)p->rows.count; i += dir) {
        const NavRowRef& r = p->rows.data[i];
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

// ---- drawing pieces ------------------------------------------------------------------------------------------------------

static f32 small_font() { return theme_font_size(0.8f) * ImGui::GetStyle().FontScaleMain * theme_scale(); }

// "TITLE (n)" in the small medium font, vertically centered in [y, y + h), cut to max_w. Returns the right edge.
static f32 title_with_count(ImDrawList* dl, f32 x, f32 y, f32 h, f32 max_w, const char* title, const u32* count, ImVec4 title_col) {
    const ImU32 dim = ui_col(g_pal.on_surface_variant);
    const f32 fs = small_font(), ty = floorf(y + (h - fs) * 0.5f);
    char num[16] = {};
    f32 pill = 0.0f;
    if (count) {
        snprintf(num, sizeof(num), "%u", *count);
        pill = g_fonts.medium->CalcTextSizeA(fs, FLT_MAX, 0.0f, num).x + ui_px(8);
    }
    const f32 tmax = fmaxf(max_w - (pill > 0.0f ? pill + ui_px(6) : 0.0f), 0.0f);
    ImGui::PushFont(g_fonts.medium, theme_font_size(0.8f));
    const f32 tw = ui_text_ellipsis(dl, ImVec2(x, floorf(y + (h - ImGui::GetFontSize()) * 0.5f)), tmax, title, ui_col(title_col));
    ImGui::PopFont();
    if (pill <= 0.0f) return x + tw;
    const f32 px = x + tw + ui_px(6), ph = floorf(fs + ui_px(2)), py = floorf(y + (h - ph) * 0.5f);
    dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pill, py + ph), ui_col(g_pal.container_highest), ph * 0.5f);
    dl->AddText(g_fonts.medium, fs, ImVec2(px + ui_px(4), ty), dim, num);
    return px + pill;
}

// A square "+" button at the cursor; true when pressed. Remembers where a popup it opens should appear.
static bool plus_button(const char* tip, f32 size, f32 h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b = ImGui::GetCursorScreenPos();
    dev_item_label(tip);
    const bool pressed = ImGui::InvisibleButton("##add", ImVec2(size, h));
    const bool hov = ImGui::IsItemHovered();
    if (hov) {
        dl->AddRectFilled(ImVec2(b.x + ui_px(2), b.y + ui_px(2)), ImVec2(b.x + size - ui_px(2), b.y + h - ui_px(2)),
                          ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.10f)), ui_px(3));
        theme_tooltip("%s", tip);
    }
    icon_draw(dl, ICON_PLUS, ImVec2(floorf(b.x + size * 0.5f), floorf(b.y + h * 0.5f)), ui_px(12),
              ui_col(hov ? g_pal.on_surface : g_pal.on_surface_variant));
    if (pressed) s_add_pos = ImVec2(b.x, b.y + h);
    return pressed;
}

// A section's "+" (or the panel's for a one-section panel): its action, or its popup.
static void section_add(NavSectionDesc& d, u8 si) {
    if (d.add_popup) {
        s_add_sec = si;
        s_add_request = true;
    } else if (d.add) {
        d.add();
    }
}

// The panel's header strip (theme_header_height, as the other panes' headers): title, count, "+".
static void panel_header(NavPanelState* p, NavSectionDesc* secs, u32 n, f32 w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 h = theme_header_height();
    // The "+": a one-section panel adds to it; the refs panel offers its sections' add actions.
    NavSectionDesc* one = !has_headers(p) && p->first < n ? &secs[p->first] : nullptr;
    bool any_add = false;
    for (u32 si = p->first; si < p->last && si < n; ++si) any_add |= secs[si].add != nullptr;
    const bool add = one ? one->add != nullptr : any_add;
    const f32 add_w = add ? h : 0.0f;
    const u32* count = one ? &p->counts[p->first] : nullptr;
    // On the card color like the middle pane's tab strip (one header band across the window), the title brighter
    // than the section headers below it.
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), ui_col(g_pal.card));
    title_with_count(dl, a.x + theme_section_pad(), a.y, h, w - theme_section_pad() - add_w - ui_px(4), p->title, count, g_pal.on_surface);
    if (add) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + w - add_w, a.y));
        if (plus_button(one ? one->add_tip : "Add...", add_w, h - 1.0f)) {
            if (one) section_add(*one, p->first);
            else {
                s_add_sec = NAV_ADD_PANEL;
                s_add_request = true;
            }
        }
    }
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ui_col(g_pal.outline_variant));
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
}

static f32 filter_row_height() { return ImGui::GetFrameHeight() + theme_px(4) * 2.0f; }

static void filter_box(NavPanelState* p, NavSectionDesc* secs, u32 n, f32 w) {
    static const char* const hints[NAV_SECTION_COUNT] = { "Filter repositories", "Filter branches", "Filter remote branches",
                                                          "Filter tags", "Filter stashes", "Filter worktrees" };
    static const char* const labels[NAV_PANEL_COUNT] = { "Filter repositories", "Filter refs" };
    const u8 panel = (u8)(p - s_panels);
    const f32 pad = theme_px(5), row = filter_row_height();
    const ImVec2 row_a = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(row_a.x + pad, floorf(row_a.y + (row - ImGui::GetFrameHeight()) * 0.5f)));
    const bool clear = p->filter[0] || p->scope < NAV_SECTION_COUNT;
    const f32 xw = clear ? ImGui::GetFrameHeight() : 0.0f;
    ImGui::SetNextItemWidth(fmaxf(w - pad * 2.0f - xw, 1.0f));
    if (p->focus_filter) {
        ImGui::SetKeyboardFocusHere();
        p->focus_filter = false;
    }
    char before[256];
    memcpy(before, p->filter, sizeof(before));
    dev_item_label(labels[panel]);
    const bool enter = ImGui::InputTextWithHint("##nav_filter", p->scope < NAV_SECTION_COUNT ? hints[p->scope] : p->hint, p->filter,
                                                sizeof(p->filter), ImGuiInputTextFlags_EnterReturnsTrue);
    const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused();
    if (active) s_active = panel;
    if (strcmp(before, p->filter)) {
        p->has_cursor = false;
        build_rows(p, secs, n);
        const i32 first = next_item(p, secs, 0, 1);
        if (first >= 0 && p->filter[0]) set_cursor(secs, p->rows.data[first].section, p->rows.data[first].row);
    }
    if (active && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        p->filter[0] = 0;
        p->scope = NAV_SECTION_COUNT;
        ImGui::ClearActiveID();
    }
    if (enter) {
        const i32 ci = cursor_index(p, secs);
        const i32 i = ci >= 0 ? ci : next_item(p, secs, 0, 1);
        if (i >= 0) activate(secs, p->rows.data[i]);
        p->focus_filter = true;     // stay in the filter (Enter, type again)
    }
    if (clear) {
        ImGui::SameLine(0.0f, 0.0f);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const f32 b = ImGui::GetFrameHeight();
        if (ImGui::InvisibleButton("##nav_clear", ImVec2(b, b))) {
            p->filter[0] = 0;
            p->scope = NAV_SECTION_COUNT;
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) theme_tooltip("Clear the filter (Esc)");
        icon_draw(ImGui::GetWindowDrawList(), ICON_X, ImVec2(floorf(a.x + b * 0.5f), floorf(a.y + b * 0.5f)), ui_px(10),
                  ui_col(hov ? g_pal.on_surface : g_pal.on_surface_variant));
    }
    ImGui::SetCursorScreenPos(ImVec2(row_a.x, row_a.y + row));
}

// A collapsible section header row inside the refs panel.
static void draw_header(NavPanelState* p, NavSectionDesc& d, u8 si, f32 w, f32 rh) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool filtering = p->filter[0] != 0;
    const bool closed = !filtering && section_closed(p, si);
    const f32 add_w = d.add ? rh : 0.0f;
    ImGui::PushID(si);
    dev_item_label(d.title);
    if (ImGui::InvisibleButton("##hdr", ImVec2(fmaxf(w - add_w, 1.0f), rh)) && !filtering) {
        g_settings.nav_collapsed ^= 1u << si;
        settings_dirty();
    }
    const bool hov = ImGui::IsItemHovered();
    if (hov) dl->AddRectFilled(a, ImVec2(a.x + w, a.y + rh), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.04f)));
    icon_draw(dl, closed ? ICON_CHEVRON_RIGHT : ICON_CHEVRON_DOWN, ImVec2(floorf(a.x + ui_px(11)), floorf(a.y + rh * 0.5f)), ui_px(9),
              ui_col(g_pal.on_surface_variant));
    title_with_count(dl, a.x + ui_px(20), a.y, rh, w - ui_px(20) - add_w - ui_px(4), d.title, &p->counts[si], g_pal.on_surface_variant);
    if (d.add) {
        ImGui::SameLine(0.0f, 0.0f);
        if (plus_button(d.add_tip, add_w, rh)) section_add(d, si);
    }
    ImGui::PopID();
}

static void draw_item(NavPanelState* p, NavSectionDesc* secs, const NavRowRef& r, f32 w, f32 rh, bool focused) {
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
    const bool is_cursor = p->has_cursor && p->cursor_sec == r.section && !strcmp(p->cursor_key, item_key(it));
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
        const bool closed = !p->filter[0] && group_closed(r.section, item_key(it));
        icon_draw(dl, closed ? ICON_CHEVRON_RIGHT : ICON_CHEVRON_DOWN, ImVec2(floorf(x + ui_px(4)), cy), ui_px(9), dim);
        x += ui_px(12);
    }
    icon_draw(dl, it.current ? ICON_CHECK : it.icon, ImVec2(floorf(x + is * 0.5f), cy), is, it.current ? ui_col(g_pal.primary) : dim);
    x += is + ui_px(7);
    // Right part: detail (dim, small) and badge.
    f32 right_x = a.x + w - ui_px(8);
    const f32 fs = small_font();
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
    if (hov && it.tip && it.tip[0]) theme_tooltip("%s", it.tip);
    else if (hov && it.label && ImGui::CalcTextSize(it.label).x > right_x - x) theme_tooltip("%s", it.label);

    if (pressed) {
        set_cursor(secs, r.section, r.row);
        if (it.group) group_toggle(r.section, item_key(it));
        else if (d.click) d.click(r.row);
    }
    if (dbl && !it.group && d.activate) d.activate(r.row);
    if (right && d.menu) {
        if (!it.group) set_cursor(secs, r.section, r.row);
        s_menu_sec = r.section;
        snprintf(s_menu_key, sizeof(s_menu_key), "%s", item_key(it));
        s_menu_request = true;
    }
}

static void keyboard(NavPanelState* p, NavSectionDesc* secs, bool focused) {
    if (!focused || ImGui::GetTopMostPopupModal()) return;
    const i32 ci = cursor_index(p, secs);
    i32 to = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) to = next_item(p, secs, ci >= 0 ? ci + 1 : 0, 1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) to = ci > 0 ? next_item(p, secs, ci - 1, -1) : -1;
    if (to >= 0) {
        set_cursor(secs, p->rows.data[to].section, p->rows.data[to].row);
        p->scroll_to_cursor = true;
    }
    if (!ImGui::GetIO().WantTextInput && ci >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
        activate(secs, p->rows.data[ci]);
}

// One panel as a child window of `size`: header strip, filter row, scrolling rows.
static void panel_draw(NavPanelState* p, const char* id, NavSectionDesc* secs, u32 n, ImVec2 size) {
    ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const f32 w = size.x;
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    if (focused) s_active = (u8)(p - s_panels);
    build_rows(p, secs, n);             // counts for the header
    panel_header(p, secs, n, w);
    filter_box(p, secs, n, w);
    build_rows(p, secs, n);
    keyboard(p, secs, focused);

    const f32 rh = theme_row_height();
    ImGui::BeginChild("##list", ImVec2(w, fmaxf(ImGui::GetContentRegionAvail().y, 1.0f)), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    const f32 lw = ImGui::GetContentRegionAvail().x;
    if (p->scroll_to_section >= 0) {
        for (u32 i = 0; i < p->rows.count; ++i)
            if (p->rows.data[i].section == (u8)p->scroll_to_section) {
                ImGui::SetScrollY((f32)i * rh);
                break;
            }
        p->scroll_to_section = -1;
    }
    if (p->scroll_to_cursor) {
        const i32 ci = cursor_index(p, secs);
        if (ci >= 0) {
            const f32 y = (f32)ci * rh, top = ImGui::GetScrollY(), h = ImGui::GetWindowHeight();
            if (y < top) ImGui::SetScrollY(y);
            else if (y + rh > top + h) ImGui::SetScrollY(y + rh - h);
        }
        p->scroll_to_cursor = false;
    }
    ImGuiListClipper clip;
    clip.Begin((int)p->rows.count, rh);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const NavRowRef r = p->rows.data[i];
            if (r.header) {
                draw_header(p, secs[r.section], r.section, lw, rh);
            } else if (r.row == NAV_HINT_ROW) {
                const ImVec2 q = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImVec2(lw, rh));
                ui_text_ellipsis(ImGui::GetWindowDrawList(), ImVec2(q.x + theme_section_pad(), floorf(q.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)),
                                 lw - theme_section_pad() * 2.0f, secs[r.section].empty_hint, ui_col(g_pal.on_surface_variant));
            } else {
                draw_item(p, secs, r, lw, rh, focused);
            }
        }
    clip.End();
    if (!p->rows.count) {
        const ImVec2 q = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(lw, rh));
        ui_text_ellipsis(ImGui::GetWindowDrawList(), ImVec2(q.x + theme_section_pad(), floorf(q.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)),
                         lw - theme_section_pad() * 2.0f, "Nothing matches.", ui_col(g_pal.on_surface_variant));
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

// The line between the panels: a grab (its own child, on top of both panels) that drags the share of the top one.
static void panel_splitter(ImVec2 origin, f32 w, f32 total_h, f32 top_h, f32 min_top, f32 max_top) {
    const f32 grab = ui_px(7), y = origin.y + top_h;
    ImGui::SetCursorScreenPos(ImVec2(origin.x, y - floorf(grab * 0.5f)));
    ImGui::BeginChild("##panel_split", ImVec2(w, grab), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    dev_item_label("Panel splitter");
    ImGui::InvisibleButton("##grab", ImVec2(w, grab));
    const bool hov = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    if (hov || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (active && total_h > 0.0f) {
        const f32 t = fminf(fmaxf(ImGui::GetIO().MousePos.y - origin.y, min_top), max_top);
        const f32 ratio = floorf(t) / total_h;
        if (ratio != g_settings.nav_split) {
            g_settings.nav_split = ratio;
            settings_dirty();
        }
    }
    const ImU32 col = active ? ui_col(g_pal.primary) : hov ? ui_col(g_pal.outline) : ImGui::GetColorU32(ImGuiCol_Border);
    const f32 lw = active || hov ? ui_px(2) : 1.0f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(origin.x, y - (lw > 1.0f ? 1.0f : 0.0f)), ImVec2(origin.x + w, y - (lw > 1.0f ? 1.0f : 0.0f) + lw), col);
    ImGui::EndChild();
}

static void popups(NavSectionDesc* secs, u32 n) {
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
        if (s_add_sec == NAV_ADD_PANEL) {
            const NavPanelState& p = s_panels[NAV_PANEL_REFS];
            for (u32 si = p.first; si < p.last && si < n; ++si) {
                if (secs[si].add && !secs[si].add_popup && ImGui::MenuItem(secs[si].add_tip)) secs[si].add();
            }
        } else if (s_add_sec < n && secs[s_add_sec].add_popup) {
            secs[s_add_sec].add_popup();
        } else {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

void nav_draw(const char* id, NavSectionDesc* secs, u32 n) {
    if (n > NAV_SECTION_COUNT) n = NAV_SECTION_COUNT;
    s_last = secs;
    s_last_count = n;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    const ImVec2 origin = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    const f32 w = fmaxf(avail.x, 1.0f), h = fmaxf(avail.y, 1.0f);
    if (n <= NAV_BRANCHES) {            // no repository open: the repositories take the column
        panel_draw(&s_panels[NAV_PANEL_REPOS], "##repos", secs, n, ImVec2(w, h));
    } else {
        // Top panel height from the saved share; both keep a header, the filter and a few rows when they fit.
        const f32 min_h = theme_header_height() + filter_row_height() + theme_row_height() * 2.0f;
        const f32 min_top = fminf(min_h, floorf(h * 0.5f)), max_top = fmaxf(h - 1.0f - min_h, floorf(h * 0.5f));
        const f32 top_h = floorf(fminf(fmaxf(g_settings.nav_split * h, min_top), max_top));
        panel_draw(&s_panels[NAV_PANEL_REPOS], "##repos", secs, n, ImVec2(w, top_h));
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + top_h + 1.0f));
        panel_draw(&s_panels[NAV_PANEL_REFS], "##refs", secs, n, ImVec2(w, fmaxf(h - top_h - 1.0f, 1.0f)));
        panel_splitter(origin, w, h, top_h, min_top, max_top);
    }
    popups(secs, n);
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
