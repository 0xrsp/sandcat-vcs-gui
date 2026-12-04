#include "app/widgets.h"
#include "app/dev_script.h"
#include "imgui_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char* const ELLIPSIS = "\xE2\x80\xA6";

f32 ui_scale() { return theme_scale() * ImGui::GetStyle().FontScaleMain; }
f32 ui_px(f32 v) { return floorf(v * ui_scale() + 0.5f); }
ImU32 ui_col(ImVec4 c) { return ImGui::ColorConvertFloat4ToU32(c); }

static ImVec4 alpha(ImVec4 c, f32 a) { return ImVec4(c.x, c.y, c.z, a); }
static f32 text_w(const char* b, const char* e = nullptr) {
    return ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, b, e).x;
}

// ---- icons -----------------------------------------------------------------------------------------

static void arrow_head(ImDrawList* dl, ImVec2 tip, ImVec2 dir, f32 len, ImU32 col) {
    const ImVec2 n(-dir.y, dir.x);
    const ImVec2 base(tip.x - dir.x * len, tip.y - dir.y * len);
    dl->AddTriangleFilled(tip, ImVec2(base.x + n.x * len * 0.75f, base.y + n.y * len * 0.75f),
                          ImVec2(base.x - n.x * len * 0.75f, base.y - n.y * len * 0.75f), col);
}

void ui_icon(ImDrawList* dl, u8 icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 t = fmaxf(1.0f, floorf(s * 0.09f + 0.5f));
    auto P = [&](f32 x, f32 y) { return ImVec2(c.x + x * s, c.y + y * s); };
    auto line = [&](f32 x0, f32 y0, f32 x1, f32 y1) { dl->AddLine(P(x0, y0), P(x1, y1), col, t); };
    auto poly = [&](const f32* xy, u32 n, bool closed) {
        for (u32 i = 0; i < n; ++i) dl->PathLineTo(P(xy[i * 2], xy[i * 2 + 1]));
        dl->PathStroke(col, t, closed ? ImDrawFlags_Closed : 0);
    };
    auto tray = [&]() {
        const f32 xy[] = { -0.40f, 0.02f, -0.40f, 0.40f, 0.40f, 0.40f, 0.40f, 0.02f };
        poly(xy, 4, false);
    };
    switch (icon) {
        case ICON_REPO:
            dl->AddRect(P(-0.34f, -0.44f), P(0.36f, 0.44f), col, s * 0.08f, t);
            line(-0.14f, -0.44f, -0.14f, 0.44f);
            line(0.02f, -0.24f, 0.20f, -0.24f);
            break;
        case ICON_BRANCH: {
            const f32 r = 0.11f * s;
            dl->AddCircle(P(-0.20f, -0.32f), r, col, 12, t);
            dl->AddCircle(P(-0.20f, 0.32f), r, col, 12, t);
            dl->AddCircle(P(0.22f, -0.24f), r, col, 12, t);
            line(-0.20f, -0.20f, -0.20f, 0.20f);
            dl->AddBezierCubic(P(0.22f, -0.12f), P(0.22f, 0.10f), P(-0.20f, 0.02f), P(-0.20f, 0.20f), col, t);
            break;
        }
        case ICON_SYNC: {
            const f32 r = 0.34f * s;
            const f32 a0 = IM_PI * 1.05f, a1 = IM_PI * 1.85f, b0 = IM_PI * 0.05f, b1 = IM_PI * 0.85f;
            dl->PathArcTo(c, r, a0, a1, 12);
            dl->PathStroke(col, t);
            dl->PathArcTo(c, r, b0, b1, 12);
            dl->PathStroke(col, t);
            arrow_head(dl, ImVec2(c.x + cosf(a1) * r - sinf(a1) * s * 0.10f, c.y + sinf(a1) * r + cosf(a1) * s * 0.10f),
                       ImVec2(-sinf(a1), cosf(a1)), s * 0.20f, col);
            arrow_head(dl, ImVec2(c.x + cosf(b1) * r - sinf(b1) * s * 0.10f, c.y + sinf(b1) * r + cosf(b1) * s * 0.10f),
                       ImVec2(-sinf(b1), cosf(b1)), s * 0.20f, col);
            break;
        }
        case ICON_PUSH:
            line(0.0f, 0.24f, 0.0f, -0.30f);
            arrow_head(dl, P(0.0f, -0.46f), ImVec2(0, -1), s * 0.24f, col);
            line(-0.34f, 0.42f, 0.34f, 0.42f);
            break;
        case ICON_PULL:
            line(0.0f, -0.46f, 0.0f, 0.10f);
            arrow_head(dl, P(0.0f, 0.26f), ImVec2(0, 1), s * 0.24f, col);
            line(-0.34f, 0.42f, 0.34f, 0.42f);
            break;
        case ICON_PUBLISH:
            tray();
            line(0.0f, 0.24f, 0.0f, -0.26f);
            arrow_head(dl, P(0.0f, -0.46f), ImVec2(0, -1), s * 0.22f, col);
            break;
        case ICON_CLONE:
            tray();
            line(0.0f, -0.46f, 0.0f, 0.06f);
            arrow_head(dl, P(0.0f, 0.26f), ImVec2(0, 1), s * 0.22f, col);
            break;
        case ICON_CHEVRON_DOWN: {
            const f32 xy[] = { -0.26f, -0.12f, 0.0f, 0.14f, 0.26f, -0.12f };
            poly(xy, 3, false);
            break;
        }
        case ICON_CHEVRON_RIGHT: {
            const f32 xy[] = { -0.12f, -0.26f, 0.14f, 0.0f, -0.12f, 0.26f };
            poly(xy, 3, false);
            break;
        }
        case ICON_CHECK: {
            const f32 xy[] = { -0.32f, 0.02f, -0.10f, 0.24f, 0.32f, -0.22f };
            poly(xy, 3, false);
            break;
        }
        case ICON_X:
            line(-0.26f, -0.26f, 0.26f, 0.26f);
            line(-0.26f, 0.26f, 0.26f, -0.26f);
            break;
        case ICON_DOT: dl->AddCircleFilled(c, s * 0.26f, col, 16); break;
        case ICON_INFO:
            dl->AddCircle(c, s * 0.44f, col, 24, t);
            dl->AddCircleFilled(P(0.0f, -0.20f), t * 0.9f, col, 8);
            line(0.0f, -0.04f, 0.0f, 0.24f);
            break;
        case ICON_WARN: {
            const f32 xy[] = { 0.0f, -0.42f, 0.46f, 0.38f, -0.46f, 0.38f };
            poly(xy, 3, true);
            line(0.0f, -0.12f, 0.0f, 0.10f);
            dl->AddCircleFilled(P(0.0f, 0.24f), t * 0.9f, col, 8);
            break;
        }
        case ICON_ERROR:
            dl->AddCircle(c, s * 0.44f, col, 24, t);
            line(-0.16f, -0.16f, 0.16f, 0.16f);
            line(-0.16f, 0.16f, 0.16f, -0.16f);
            break;
        case ICON_FOLDER: {
            const f32 xy[] = { -0.44f, -0.34f, -0.10f, -0.34f, 0.02f, -0.22f, 0.44f, -0.22f, 0.44f, 0.36f, -0.44f, 0.36f };
            poly(xy, 6, true);
            break;
        }
        case ICON_PLUS:
            line(-0.30f, 0.0f, 0.30f, 0.0f);
            line(0.0f, -0.30f, 0.0f, 0.30f);
            break;
        case ICON_FILE: {
            const f32 xy[] = { -0.32f, -0.44f, 0.10f, -0.44f, 0.32f, -0.22f, 0.32f, 0.44f, -0.32f, 0.44f };
            poly(xy, 5, true);
            const f32 fold[] = { 0.10f, -0.44f, 0.10f, -0.22f, 0.32f, -0.22f };
            poly(fold, 3, false);
            break;
        }
        case ICON_SEARCH:
            dl->AddCircle(P(-0.08f, -0.08f), s * 0.28f, col, 20, t);
            line(0.13f, 0.13f, 0.40f, 0.40f);
            break;
        case ICON_COMMIT:
            dl->AddCircle(c, s * 0.20f, col, 16, t);
            line(-0.48f, 0.0f, -0.20f, 0.0f);
            line(0.20f, 0.0f, 0.48f, 0.0f);
            break;
        case ICON_CI:
            dl->AddCircle(c, s * 0.40f, col, 20, t);
            dl->AddCircleFilled(c, s * 0.17f, col, 12);
            break;
        default: break;
    }
}

// ---- checkboxes, badges, paths ------------------------------------------------------------------------

void ui_draw_check(ImDrawList* dl, ImVec2 a, f32 s, u8 state, bool hovered) {
    a = ImVec2(floorf(a.x), floorf(a.y));
    s = floorf(s);
    const ImVec2 b(a.x + s, a.y + s);
    const f32 r = ui_px(2);
    if (state == CHECK_OFF) {
        dl->AddRectFilled(a, b, ui_col(hovered ? g_pal.container_high : g_pal.container), r);
        dl->AddRect(a, b, ui_col(hovered ? g_pal.on_surface_variant : g_pal.outline), r, 1.0f);
        return;
    }
    const ImVec4 fill = hovered ? theme_mix(g_pal.primary, g_pal.on_surface, 0.12f) : g_pal.primary;
    dl->AddRectFilled(a, b, ui_col(fill), r);
    const ImU32 mark = ui_col(g_pal.on_primary);
    const f32 t = fmaxf(1.5f, floorf(s * 0.14f + 0.5f));
    if (state == CHECK_ON) {
        dl->PathLineTo(ImVec2(a.x + s * 0.22f, a.y + s * 0.52f));
        dl->PathLineTo(ImVec2(a.x + s * 0.42f, a.y + s * 0.72f));
        dl->PathLineTo(ImVec2(a.x + s * 0.78f, a.y + s * 0.30f));
        dl->PathStroke(mark, t);
    } else {
        const f32 y = floorf(a.y + s * 0.5f - t * 0.5f);
        dl->AddRectFilled(ImVec2(a.x + s * 0.24f, y), ImVec2(a.x + s * 0.76f, y + t), mark);
    }
}

bool ui_checkbox_tri(const char* id, u8 state, f32 size) {
    if (size <= 0.0f) size = ui_px(13);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
    ui_draw_check(ImGui::GetWindowDrawList(), a, size, state, ImGui::IsItemHovered());
    return pressed;
}

const char* ui_badge_name(u8 badge) {
    static const char* const names[BADGE_COUNT] = { "Modified", "Added", "Deleted", "Renamed", "Copied", "Type changed",
                                                    "Untracked", "Conflicted", "Ignored" };
    return badge < BADGE_COUNT ? names[badge] : "?";
}

void ui_status_badge(ImDrawList* dl, ImVec2 a, f32 s, u8 badge) {
    if (badge >= BADGE_COUNT) badge = BADGE_MODIFIED;
    a = ImVec2(floorf(a.x), floorf(a.y));
    s = floorf(s);
    const ImVec2 b(a.x + s, a.y + s), c(a.x + s * 0.5f, a.y + s * 0.5f);
    const f32 r = ui_px(2), t = fmaxf(1.0f, floorf(s * 0.12f + 0.5f));
    const ImU32 fg = g_badge.fg[badge];
    dl->AddRectFilled(a, b, g_badge.bg[badge], r);
    dl->AddRect(a, b, fg, r, 1.0f);
    const f32 g = s * 0.26f;
    auto hline = [&]() { dl->AddRectFilled(ImVec2(c.x - g, floorf(c.y - t * 0.5f)), ImVec2(c.x + g, floorf(c.y - t * 0.5f) + t), fg); };
    auto vline = [&]() { dl->AddRectFilled(ImVec2(floorf(c.x - t * 0.5f), c.y - g), ImVec2(floorf(c.x - t * 0.5f) + t, c.y + g), fg); };
    switch (badge) {
        case BADGE_MODIFIED: dl->AddCircleFilled(c, s * 0.17f, fg, 12); break;
        case BADGE_ADDED:
        case BADGE_UNTRACKED: hline(); vline(); break;
        case BADGE_DELETED: hline(); break;
        case BADGE_RENAMED:
            dl->AddLine(ImVec2(c.x - g, c.y), ImVec2(c.x + g * 0.4f, c.y), fg, t);
            arrow_head(dl, ImVec2(c.x + g * 1.05f, c.y), ImVec2(1, 0), s * 0.22f, fg);
            break;
        case BADGE_CONFLICTED:
            dl->AddRectFilled(ImVec2(floorf(c.x - t * 0.5f), c.y - g * 1.1f), ImVec2(floorf(c.x - t * 0.5f) + t, c.y + g * 0.25f), fg);
            dl->AddRectFilled(ImVec2(floorf(c.x - t * 0.5f), c.y + g * 0.6f), ImVec2(floorf(c.x - t * 0.5f) + t, c.y + g * 0.6f + t), fg);
            break;
        default: {
            const char* letter = badge == BADGE_COPIED ? "C" : badge == BADGE_TYPECHANGE ? "T" : "I";
            const f32 fs = floorf(s * 0.78f);
            const ImVec2 ts = g_fonts.medium->CalcTextSizeA(fs, FLT_MAX, 0.0f, letter);
            dl->AddText(g_fonts.medium, fs, ImVec2(floorf(c.x - ts.x * 0.5f), floorf(c.y - ts.y * 0.5f)), fg, letter);
            break;
        }
    }
}

f32 ui_text_ellipsis(ImDrawList* dl, ImVec2 pos, f32 max_w, const char* text, ImU32 col) {
    ImFont* f = ImGui::GetFont();
    const f32 fs = ImGui::GetFontSize();
    const f32 w = text_w(text);
    if (w <= max_w) {
        dl->AddText(f, fs, pos, col, text);
        return w;
    }
    const f32 ell = text_w(ELLIPSIS);
    const char* end = text + strlen(text);
    const char* cut = text;
    // Longest prefix (whole UTF-8 sequences) that fits with the ellipsis.
    for (const char* p = text; p < end;) {
        unsigned int cp;
        const int n = ImTextCharFromUtf8(&cp, p, end);
        if (text_w(text, p + n) + ell > max_w) break;
        p += n > 0 ? n : 1;
        cut = p;
    }
    dl->AddText(f, fs, pos, col, text, cut);
    const f32 cw = text_w(text, cut);
    dl->AddText(f, fs, ImVec2(pos.x + cw, pos.y), col, ELLIPSIS);
    return cw + ell;
}

f32 ui_path_text(ImDrawList* dl, ImVec2 pos, f32 max_w, const char* path, ImU32 dir_col, ImU32 name_col) {
    ImFont* f = ImGui::GetFont();
    const f32 fs = ImGui::GetFontSize();
    const char* slash = strrchr(path, '/');
    const char* name = slash ? slash + 1 : path;
    const f32 name_w = text_w(name), dir_w = text_w(path, name);
    if (dir_w + name_w <= max_w) {
        dl->AddText(f, fs, pos, dir_col, path, name);
        dl->AddText(f, fs, ImVec2(pos.x + dir_w, pos.y), name_col, name);
        return dir_w + name_w;
    }
    const f32 ell = text_w(ELLIPSIS);
    if (name == path || name_w + ell > max_w) return ui_text_ellipsis(dl, pos, max_w, name, name_col);
    // Drop leading characters of the directory until "…" + the rest fits before the name.
    const f32 avail = max_w - name_w - ell;
    const char* d = path;
    while (d < name && text_w(d, name) > avail) {
        unsigned int cp;
        const int n = ImTextCharFromUtf8(&cp, d, name);
        d += n > 0 ? n : 1;
    }
    dl->AddText(f, fs, pos, dir_col, ELLIPSIS);
    dl->AddText(f, fs, ImVec2(pos.x + ell, pos.y), dir_col, d, name);
    const f32 dw = text_w(d, name);
    dl->AddText(f, fs, ImVec2(pos.x + ell + dw, pos.y), name_col, name);
    return ell + dw + name_w;
}

const char* ui_time_ago(i64 t, char* buf, u32 cap) {
    if (t <= 0) { snprintf(buf, cap, "never"); return buf; }
    const i64 d = (i64)_time64(nullptr) - t;
    auto unit = [&](i64 n, const char* name) { snprintf(buf, cap, "%lld %s%s ago", (long long)n, name, n == 1 ? "" : "s"); };
    if (d < 60) snprintf(buf, cap, "just now");
    else if (d < 3600) unit(d / 60, "minute");
    else if (d < 86400) unit(d / 3600, "hour");
    else if (d < 86400 * 30) unit(d / 86400, "day");
    else {
        const __time64_t tt = (__time64_t)t;
        tm lt;
        if (_localtime64_s(&lt, &tt) == 0) snprintf(buf, cap, "on %04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
        else snprintf(buf, cap, "long ago");
    }
    return buf;
}

const char* ui_time_short(i64 t, char* buf, u32 cap) {
    if (t <= 0) { snprintf(buf, cap, "-"); return buf; }
    i64 d = (i64)_time64(nullptr) - t;
    if (d < 0) d = 0;
    if (d < 60) snprintf(buf, cap, "now");
    else if (d < 3600) snprintf(buf, cap, "%lldm", (long long)(d / 60));
    else if (d < 86400) snprintf(buf, cap, "%lldh", (long long)(d / 3600));
    else if (d < 86400 * 14) snprintf(buf, cap, "%lldd", (long long)(d / 86400));
    else if (d < 86400 * 60) snprintf(buf, cap, "%lldw", (long long)(d / (86400 * 7)));
    else if (d < 86400 * 365) snprintf(buf, cap, "%lldmo", (long long)(d / (86400 * 30)));
    else snprintf(buf, cap, "%lldy", (long long)(d / (86400 * 365)));
    return buf;
}

// ---- toolbar, tabs, splitter -----------------------------------------------------------------------------

bool ui_toolbar_button(const UiToolbarButton* b, ImVec2 size) {
    ImGui::PushID(b->id);
    const ImVec2 a = ImGui::GetCursorScreenPos(), z(a.x + size.x, a.y + size.y);
    if (b->disabled) ImGui::BeginDisabled();
    dev_item_label(b->value);
    const bool pressed = ImGui::InvisibleButton("##tb", size);
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    if (b->disabled) ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (b->open) dl->AddRectFilled(a, z, ui_col(g_pal.card));
    else if (!b->disabled && (held || hov)) dl->AddRectFilled(a, z, ui_col(alpha(g_pal.on_surface, held ? 0.10f : 0.05f)));

    const f32 pad = ui_px(10), icon = ui_px(14);
    const f32 fade = b->disabled ? 0.45f : 0.0f;
    const ImU32 fg = theme_mix_u32(g_pal.on_surface, g_pal.page, fade);
    const ImU32 dim = theme_mix_u32(g_pal.on_surface_variant, g_pal.page, fade);
    ui_icon(dl, b->icon, ImVec2(floorf(a.x + pad + icon * 0.5f), floorf(a.y + size.y * 0.5f)), icon, fg);
    const f32 tx = a.x + pad + icon + ui_px(8);
    const f32 right = z.x - (b->dropdown ? pad + ui_px(10) + ui_px(6) : pad);

    ImGui::PushFont(g_fonts.regular, theme_font_size(0.8f));
    const f32 th = ImGui::GetTextLineHeight();
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.0f));
    const f32 vh = ImGui::GetTextLineHeight();
    ImGui::PopFont();
    const f32 y = floorf(a.y + (size.y - th - vh - ui_px(1)) * 0.5f);
    ui_text_ellipsis(dl, ImVec2(tx, y), right - tx, b->title ? b->title : "", dim);
    ImGui::PopFont();
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.0f));
    ui_text_ellipsis(dl, ImVec2(tx, y + th + ui_px(1)), right - tx, b->value ? b->value : "", fg);
    ImGui::PopFont();
    if (b->dropdown) ui_icon(dl, ICON_CHEVRON_DOWN, ImVec2(floorf(z.x - pad - ui_px(5)), floorf(a.y + size.y * 0.5f)), ui_px(10), dim);
    if (b->progress >= 0.0f) {
        const f32 h = ui_px(2);
        dl->AddRectFilled(ImVec2(a.x, z.y - h), z, ui_col(g_pal.container_highest));
        dl->AddRectFilled(ImVec2(a.x, z.y - h), ImVec2(a.x + size.x * fminf(b->progress, 1.0f), z.y), ui_col(g_pal.primary));
    }
    ImGui::PopID();
    return pressed && !b->disabled;
}

bool ui_tabs(const char* id, const char* const* labels, const u32* counts, u32 count, u8* sel) {
    ImGui::PushID(id);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, h = theme_tab_height();
    const f32 tw = floorf(w / (f32)(count ? count : 1));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), ui_col(g_pal.outline_variant));
    bool changed = false;
    for (u32 i = 0; i < count; ++i) {
        const f32 x0 = a.x + tw * (f32)i, x1 = i + 1 == count ? a.x + w : x0 + tw;
        if (i) ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushID((int)i);
        dev_item_label(labels[i]);
        if (ImGui::InvisibleButton("##tab", ImVec2(x1 - x0, h)) && *sel != i) { *sel = (u8)i; changed = true; }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = *sel == i;
        if (hov && !on) dl->AddRectFilled(ImVec2(x0, a.y), ImVec2(x1, a.y + h - 1.0f), ui_col(alpha(g_pal.on_surface, 0.04f)));
        ImGui::PushFont(on ? g_fonts.medium : g_fonts.regular, 0.0f);
        const f32 lw = text_w(labels[i]);
        char num[16] = {};
        f32 pill_w = 0.0f;
        const f32 small = theme_font_size(0.85f) * ImGui::GetStyle().FontScaleMain * theme_scale();
        if (counts && counts[i]) {
            snprintf(num, sizeof(num), "%u", counts[i]);
            pill_w = floorf(g_fonts.medium->CalcTextSizeA(small, FLT_MAX, 0.0f, num).x + ui_px(8));
        }
        const f32 gap = pill_w > 0.0f ? ui_px(5) : 0.0f;
        const f32 lx = floorf(x0 + (x1 - x0 - lw - gap - pill_w) * 0.5f);
        const f32 ly = floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
        dl->AddText(ImVec2(lx, ly), ui_col(on || hov ? g_pal.on_surface : g_pal.on_surface_variant), labels[i]);
        ImGui::PopFont();
        if (pill_w > 0.0f) {
            const f32 ph = floorf(small + ui_px(2)), px = lx + lw + gap, py = floorf(a.y + (h - ph) * 0.5f);
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pill_w, py + ph), ui_col(g_pal.container_highest), ph * 0.5f);
            dl->AddText(g_fonts.medium, small, ImVec2(floorf(px + ui_px(4)), floorf(py + (ph - small) * 0.5f)),
                        ui_col(g_pal.on_surface_variant), num);
        }
        if (on) dl->AddRectFilled(ImVec2(x0, a.y + h - ui_px(2)), ImVec2(x1, a.y + h), ui_col(g_pal.primary));
    }
    ImGui::PopID();
    return changed;
}

bool ui_splitter(const char* id, f32* width, f32 min_w, f32 max_w, f32 height) {
    const f32 grab = ui_px(7), sc = ui_scale();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 pane_left = a.x - *width * sc;
    ImGui::SetCursorScreenPos(ImVec2(a.x - floorf(grab * 0.5f), a.y));
    ImGui::InvisibleButton(id, ImVec2(grab, height));
    const bool hov = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    if (hov || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    bool changed = false;
    if (active) {
        f32 w = (ImGui::GetIO().MousePos.x - pane_left) / sc;
        if (w > max_w) w = max_w;
        if (w < min_w) w = min_w;
        w = floorf(w);
        changed = w != *width;
        *width = w;
    }
    const ImU32 col = active ? ui_col(g_pal.primary) : hov ? ui_col(g_pal.outline) : ImGui::GetColorU32(ImGuiCol_Border);
    const f32 lw = active || hov ? ui_px(2) : 1.0f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x - (lw > 1.0f ? 1.0f : 0.0f), a.y), ImVec2(a.x - (lw > 1.0f ? 1.0f : 0.0f) + lw, a.y + height), col);
    return changed;
}

// ---- banners, empty states, buttons --------------------------------------------------------------------

// Outlined (or filled) small button at the cursor with the given height.
static f32 flat_button_w(const char* label) {
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 w = floorf(ImGui::CalcTextSize(label, nullptr, true).x + ui_px(14));
    ImGui::PopFont();
    return w;
}

static bool flat_button(const char* label, f32 h, bool primary) {
    const ImVec2 size(flat_button_w(label), h);
    ImGui::PushFont(g_fonts.medium, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui_px(7), 0.0f));
    const ImVec4 bg = primary ? g_pal.primary : ImVec4(0, 0, 0, 0), fg = primary ? g_pal.on_primary : g_pal.on_surface;
    ImGui::PushStyleColor(ImGuiCol_Button, primary ? bg : alpha(g_pal.card, 0.6f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, primary ? theme_mix(bg, fg, 0.10f) : alpha(g_pal.on_surface, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, primary ? theme_mix(bg, fg, 0.18f) : alpha(g_pal.on_surface, 0.14f));
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    ImGui::PushStyleColor(ImGuiCol_Border, primary ? bg : g_pal.outline);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    return pressed;
}

i32 ui_banner(const char* id, u8 kind, const char* text, const char* const* actions, u32 action_count, bool closable) {
    static const u8 icons[] = { ICON_INFO, ICON_CHECK, ICON_WARN, ICON_ERROR };
    const ImVec4 accent = kind == BANNER_SUCCESS ? g_pal.ok : kind == BANNER_WARN ? g_pal.warn : kind == BANNER_ERROR ? g_pal.error : g_pal.primary;
    dev_note_banner(text);
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x;
    // One slim line (theme_banner_height): icon, text cut with "…" (full text in a tooltip), small inline buttons.
    const f32 pad = theme_section_pad(), icon = theme_icon_size(), gap = ui_px(4);
    const f32 h = theme_banner_height(), bh = floorf(ImGui::GetTextLineHeight() + ui_px(4));
    if (action_count > 3) action_count = 3;
    f32 buttons_w = 0.0f;
    for (u32 i = 0; i < action_count; ++i) buttons_w += flat_button_w(actions[i]) + gap;
    if (closable) buttons_w += bh + gap;
    const f32 tx = a.x + pad + icon + ui_px(6);
    const f32 text_max = fmaxf(ui_px(60), a.x + w - pad - buttons_w - ui_px(6) - tx);
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, accent, theme_is_dark() ? 0.16f : 0.10f));
    dl->AddRectFilled(a, ImVec2(a.x + ui_px(2), a.y + h), ui_col(accent));
    dl->AddRectFilled(ImVec2(a.x, a.y + h - 1.0f), ImVec2(a.x + w, a.y + h), theme_mix_u32(g_pal.card, accent, 0.35f));
    ui_icon(dl, icons[kind < 4 ? kind : 0], ImVec2(floorf(a.x + pad + icon * 0.5f), floorf(a.y + h * 0.5f)), icon, ui_col(accent));
    // Single line: line breaks in the text (git messages) become the cut point.
    const char* nl = strchr(text, '\n');
    char one[1024];
    const char* line = text;
    if (nl) {
        snprintf(one, sizeof(one), "%.*s \xE2\x80\xA6", (int)(nl - text), text);
        line = one;
    }
    const ImVec2 tp(tx, floorf(a.y + (h - ImGui::GetTextLineHeight()) * 0.5f));
    const f32 drawn = ui_text_ellipsis(dl, tp, text_max, line, ui_col(g_pal.on_surface));
    const bool cut = nl || text_w(line) > text_max;
    if (cut && ImGui::IsMouseHoveringRect(tp, ImVec2(tp.x + drawn, tp.y + ImGui::GetTextLineHeight())) && ImGui::IsWindowHovered()) {
        theme_tooltip_begin();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        theme_tooltip_end();
    }
    i32 result = -1;
    f32 x = a.x + w - pad - buttons_w + gap;
    const f32 by = floorf(a.y + (h - bh) * 0.5f);
    for (u32 i = 0; i < action_count; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(x, by));
        ImGui::PushID((int)i);
        if (flat_button(actions[i], bh, i == 0)) result = (i32)i;
        ImGui::PopID();
        x = ImGui::GetItemRectMax().x + gap;
    }
    if (closable) {
        ImGui::SetCursorScreenPos(ImVec2(x, by));
        if (ImGui::InvisibleButton("##close", ImVec2(bh, bh))) result = BANNER_CLOSE;
        const bool hov = ImGui::IsItemHovered();
        if (hov) dl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui_col(alpha(g_pal.on_surface, 0.08f)), ui_px(2));
        ui_icon(dl, ICON_X, ImVec2(floorf(x + bh * 0.5f), floorf(by + bh * 0.5f)), ui_px(10), ui_col(hov ? g_pal.on_surface : g_pal.on_surface_variant));
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(w, 0.0f));
    ImGui::PopID();
    return result;
}

// Wrapped text, each line centered on cx.
static f32 centered_wrapped(ImDrawList* dl, f32 cx, f32 y, f32 wrap, const char* text, ImU32 col, bool measure_only) {
    ImFont* f = ImGui::GetFont();
    const f32 fs = ImGui::GetFontSize(), lh = ImGui::GetTextLineHeight();
    const char* end = text + strlen(text);
    f32 h = 0.0f;
    for (const char* s = text; s < end;) {
        const char* e = f->CalcWordWrapPosition(fs, s, end, wrap);
        if (e <= s) e = s + 1;
        const char* nl = (const char*)memchr(s, '\n', (size_t)(e - s));
        if (nl) e = nl;
        if (!measure_only) {
            const f32 lw = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, s, e).x;
            dl->AddText(f, fs, ImVec2(floorf(cx - lw * 0.5f), y + h), col, s, e);
        }
        h += lh;
        s = e;
        while (s < end && (*s == ' ' || *s == '\n')) ++s;
    }
    return h;
}

i32 ui_empty_state(u8 icon, const char* title, const char* text, const UiEmptyAction* actions, u32 action_count) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    // Small and quiet: a modest icon, a title one step above body size, compact action rows.
    const f32 col_w = fmaxf(fminf(avail.x - ui_px(24), ui_px(360)), ui_px(60));
    const f32 cx = floorf(a.x + avail.x * 0.5f), icon_s = ui_px(28);
    bool any_detail = false;
    for (u32 i = 0; i < action_count; ++i) any_detail |= actions[i].detail != nullptr;
    const f32 lh = ImGui::GetTextLineHeight();
    const f32 btn_h = floorf(any_detail ? lh * 2.0f + ui_px(8) : lh + ui_px(10)), gap = ui_px(4);
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.1f));
    const f32 title_h = ImGui::GetTextLineHeight();
    ImGui::PopFont();
    const f32 text_h = text ? centered_wrapped(dl, cx, 0.0f, col_w, text, 0, true) : 0.0f;
    const f32 total = icon_s + ui_px(8) + title_h + ui_px(4) + text_h + (action_count ? ui_px(12) + (btn_h + gap) * (f32)action_count : 0.0f);
    f32 y = floorf(a.y + fmaxf(ui_px(12), (avail.y - total) * 0.38f));
    ui_icon(dl, icon, ImVec2(cx, floorf(y + icon_s * 0.5f)), icon_s, theme_mix_u32(g_pal.on_surface_variant, g_pal.card, 0.35f));
    y += icon_s + ui_px(8);
    ImGui::PushFont(g_fonts.medium, theme_font_size(1.1f));
    centered_wrapped(dl, cx, y, col_w, title, ui_col(g_pal.on_surface), false);
    ImGui::PopFont();
    y += title_h + ui_px(4);
    if (text) y += centered_wrapped(dl, cx, y, col_w, text, ui_col(g_pal.on_surface_variant), false);
    y += ui_px(12);
    i32 result = -1;
    const f32 x0 = floorf(cx - col_w * 0.5f);
    for (u32 i = 0; i < action_count; ++i) {
        const UiEmptyAction& ac = actions[i];
        ImGui::SetCursorScreenPos(ImVec2(x0, y));
        ImGui::PushID((int)i);
        dev_item_label(ac.label);
        if (ImGui::InvisibleButton("##act", ImVec2(col_w, btn_h))) result = (i32)i;
        const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        ImGui::PopID();
        const ImVec2 b(x0 + col_w, y + btn_h);
        const f32 r = ui_px(3);
        dl->AddRectFilled(ImVec2(x0, y), b, ui_col(held ? g_pal.container_highest : hov ? g_pal.container_high : g_pal.container), r);
        dl->AddRect(ImVec2(x0, y), b, ui_col(hov ? g_pal.outline : g_pal.outline_variant), r, 1.0f);
        const f32 is = theme_icon_size();
        ui_icon(dl, ac.icon, ImVec2(floorf(x0 + ui_px(8) + is * 0.5f), floorf(y + btn_h * 0.5f)), is, ui_col(g_pal.primary));
        const f32 tx = x0 + ui_px(8) + is + ui_px(8);
        f32 keys_w = 0.0f;
        if (ac.keys) {
            keys_w = text_w(ac.keys) + ui_px(8);
            dl->AddText(ImVec2(floorf(b.x - keys_w), floorf(y + (btn_h - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(g_pal.on_surface_variant), ac.keys);
        }
        const f32 ty = ac.detail ? floorf(y + (btn_h - lh * 2.0f) * 0.5f) : floorf(y + (btn_h - lh) * 0.5f);
        ImGui::PushFont(g_fonts.medium, 0.0f);
        ui_text_ellipsis(dl, ImVec2(tx, ty), b.x - keys_w - tx - ui_px(8), ac.label, ui_col(g_pal.on_surface));
        ImGui::PopFont();
        if (ac.detail) ui_text_ellipsis(dl, ImVec2(tx, ty + lh), b.x - keys_w - tx - ui_px(8), ac.detail, ui_col(g_pal.on_surface_variant));
        y += btn_h + gap;
    }
    return result;
}

// ---- dialog forms ----------------------------------------------------------------------------------------------

void ui_form_label(const char* text) {
    ImGui::PushFont(g_fonts.medium, 0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void ui_form_hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, g_pal.on_surface_variant);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void ui_form_gap() { ImGui::Dummy(ImVec2(0.0f, ui_px(4))); }

void ui_form_note(u8 kind, const char* text) {
    static const u8 icons[] = { ICON_INFO, ICON_CHECK, ICON_WARN, ICON_ERROR };
    const ImVec4 col = kind == BANNER_SUCCESS ? g_pal.ok : kind == BANNER_WARN ? g_pal.warn : kind == BANNER_ERROR ? g_pal.error : g_pal.primary;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const f32 is = ui_px(12), lh = ImGui::GetTextLineHeight();
    ui_icon(ImGui::GetWindowDrawList(), icons[kind < 4 ? kind : 0], ImVec2(floorf(p.x + is * 0.5f), floorf(p.y + lh * 0.5f)), is, ui_col(col));
    ImGui::SetCursorScreenPos(ImVec2(p.x + is + ui_px(6), p.y));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
}

bool ui_path_field(const char* id, const char* hint, char* buf, u32 cap) {
    ImGui::PushID(id);
    const f32 bw = ImGui::CalcTextSize("Choose...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - ui_px(4));
    ImGui::InputTextWithHint("##path", hint, buf, cap);
    ImGui::SameLine(0.0f, ui_px(4));
    const bool pressed = ImGui::Button("Choose...");
    ImGui::PopID();
    return pressed;
}

void ui_spinner(f32 size) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size, size));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(p.x + size * 0.5f, p.y + size * 0.5f);
    const f32 r = size * 0.4f, a = (f32)fmod(ImGui::GetTime() * 5.0, IM_PI * 2.0);
    dl->AddCircle(c, r, ui_col(alpha(g_pal.on_surface_variant, 0.25f)), 24, fmaxf(1.5f, size * 0.12f));
    dl->PathArcTo(c, r, a, a + IM_PI * 0.6f, 12);
    dl->PathStroke(ui_col(g_pal.primary), fmaxf(1.5f, size * 0.12f));
}

u8 ui_progress_button(const char* id, const char* label, ImVec2 size, bool busy, f32 fraction, const char* busy_text) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), z(a.x + size.x, a.y + size.y);
    const bool pressed = ImGui::InvisibleButton(id, size);
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const f32 r = ImGui::GetStyle().FrameRounding;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (!busy) {
        dl->AddRectFilled(a, z, ui_col(held ? alpha(g_pal.on_surface, 0.14f) : hov ? alpha(g_pal.on_surface, 0.08f) : ImVec4(0, 0, 0, 0)), r);
        dl->AddRect(a, z, ui_col(g_pal.outline), r, 1.0f);
        ImGui::PushFont(g_fonts.medium, 0.0f);
        const f32 lw = fminf(text_w(label), size.x - ui_px(16));
        ui_text_ellipsis(dl, ImVec2(floorf(a.x + (size.x - lw) * 0.5f), floorf(a.y + (size.y - ImGui::GetTextLineHeight()) * 0.5f)), size.x - ui_px(16), label,
                         ui_col(g_pal.on_surface));
        ImGui::PopFont();
        return pressed ? PROGBTN_CLICKED : PROGBTN_NONE;
    }
    const f32 xw = size.y;      // square cancel area at the right
    dl->AddRectFilled(a, z, ui_col(g_pal.container), r);
    dl->PushClipRect(a, ImVec2(z.x - xw, z.y), true);
    if (fraction >= 0.0f) {
        dl->AddRectFilled(a, ImVec2(a.x + (size.x - xw) * fminf(fraction, 1.0f), z.y), theme_mix_u32(g_pal.container, g_pal.primary, 0.28f), r);
    } else {    // indeterminate: a sliding segment (the loop redraws ~10x per second while tasks run)
        const f32 span = (size.x - xw) * 0.3f, t = (f32)fmod(ImGui::GetTime() * 0.8, 1.0);
        const f32 x = a.x - span + (size.x - xw + span) * t;
        dl->AddRectFilled(ImVec2(x, a.y), ImVec2(x + span, z.y), theme_mix_u32(g_pal.container, g_pal.primary, 0.28f), r);
    }
    ui_text_ellipsis(dl, ImVec2(a.x + ui_px(10), floorf(a.y + (size.y - ImGui::GetTextLineHeight()) * 0.5f)), size.x - xw - ui_px(14),
                     busy_text && busy_text[0] ? busy_text : label, ui_col(g_pal.on_surface));
    dl->PopClipRect();
    const bool on_x = hov && mouse.x >= z.x - xw;
    if (on_x) dl->AddRectFilled(ImVec2(z.x - xw, a.y), z, ui_col(alpha(g_pal.on_surface, held ? 0.14f : 0.08f)), r, ImDrawFlags_RoundRight);
    dl->AddLine(ImVec2(z.x - xw, a.y + ui_px(4)), ImVec2(z.x - xw, z.y - ui_px(4)), ui_col(g_pal.outline_variant));
    ui_icon(dl, ICON_X, ImVec2(floorf(z.x - xw * 0.5f), floorf(a.y + size.y * 0.5f)), ui_px(11), ui_col(on_x ? g_pal.on_surface : g_pal.on_surface_variant));
    dl->AddRect(a, z, ui_col(g_pal.outline), r, 1.0f);
    if (on_x) theme_tooltip("Cancel");
    return pressed && on_x ? PROGBTN_CANCEL : PROGBTN_NONE;
}

// ---- commit message ----------------------------------------------------------------------------------------

// One frame spanning `width` (drawn here, in the input's state colors) holding the text input and, at its right, the
// counter: the input's own frame is transparent and leaves the counter's room free, so text never runs under it.
bool ui_summary_input(const char* id, const char* hint, char* buf, u32 cap, f32 width) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 counter_w = floorf(text_w("-000") + ui_px(12)), h = ImGui::GetFrameHeight();
    const ImVec2 z(a.x + width, a.y + h);
    const ImGuiID iid = ImGui::GetID(id);
    const bool active = ImGui::GetActiveID() == iid;
    const bool hov = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, z);
    const bool disabled = (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    const ImGuiCol bg = active ? ImGuiCol_FrameBgActive : hov && !disabled ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg;
    dl->AddRectFilled(a, z, ImGui::GetColorU32(bg), st.FrameRounding);
    if (st.FrameBorderSize > 0.0f) dl->AddRect(a, z, ImGui::GetColorU32(ImGuiCol_Border), st.FrameRounding, st.FrameBorderSize);
    const ImVec4 none(0, 0, 0, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, none);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, none);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, none);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::SetNextItemWidth(width - counter_w);
    const bool changed = ImGui::InputTextWithHint(id, hint, buf, cap);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    const ImVec2 imin = ImGui::GetItemRectMin(), imax = ImGui::GetItemRectMax();
    // A click on the counter's part of the frame focuses the input too.
    const ImVec2 mp = ImGui::GetIO().MousePos;
    const bool on_counter = hov && mp.x >= imax.x;
    if (on_counter && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !disabled) ImGui::ActivateItemByID(iid);
    const u32 len = (u32)ImTextCountCharsFromUtf8(buf, nullptr);
    if (len) {
        char num[16];
        snprintf(num, sizeof(num), "%d", 50 - (i32)len);
        const ImU32 col = len <= 50 ? ui_col(g_pal.on_surface_variant) : len <= 72 ? ui_col(g_pal.warn) : ui_col(g_pal.error);
        dl->AddText(ImVec2(floorf(z.x - st.FramePadding.x - text_w(num)), floorf(imin.y + (h - ImGui::GetTextLineHeight()) * 0.5f)), col, num);
        if (on_counter)
            theme_tooltip(len <= 50 ? "Great commit summaries contain fewer than 50 characters."
                                        : "Summaries over 50 characters get cut off in many tools (72 at most).\n"
                                          "Place extra information in the description.");
    }
    return changed;
}

static f32 desc_height() { return floorf(ImGui::GetTextLineHeight() * 3.0f + ImGui::GetStyle().FramePadding.y * 2.0f); }
static f32 commit_button_height() { return floorf(ImGui::GetFrameHeight() + ui_px(2)); }

f32 ui_commit_message_height() {
    const f32 sp = ui_px(4);
    return ui_px(6) * 2.0f + ImGui::GetFrameHeight() + sp + desc_height() + sp + commit_button_height();
}

bool ui_commit_message(CommitMsg* m, const CommitMsgOpts* o) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x, pad = theme_section_pad(), pad_y = ui_px(6), sp = ui_px(4);
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    const f32 x = a.x + pad, iw = w - pad * 2.0f;
    ImGui::PushID("##commitmsg");

    // Summary (with its length counter inside the frame).
    ImGui::SetCursorScreenPos(ImVec2(x, a.y + pad_y));
    if (o->focus_summary) ImGui::SetKeyboardFocusHere();
    ui_summary_input("##summary", "Summary (required)", m->summary, sizeof(m->summary), iw);
    const ImVec2 smax = ImGui::GetItemRectMax();

    // Description (multi-line inputs have no hint: draw it while empty and inactive).
    ImGui::SetCursorScreenPos(ImVec2(x, smax.y + sp));
    ImGui::InputTextMultiline("##description", m->description, sizeof(m->description), ImVec2(iw, desc_height()),
                              ImGuiInputTextFlags_WordWrap);
    if (!m->description[0] && !ImGui::IsItemActive()) {
        const ImVec2 fp = ImGui::GetStyle().FramePadding, dmin = ImGui::GetItemRectMin();
        dl->AddText(ImVec2(dmin.x + fp.x, dmin.y + fp.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), "Description");
    }
    const f32 dy = ImGui::GetItemRectMax().y;

    // Commit button.
    char label[400], esc[300];
    const char* branch = o->branch && o->branch[0] ? ui_label_esc(o->branch, esc, sizeof(esc)) : "HEAD";
    if (o->busy) snprintf(label, sizeof(label), "Committing...");
    else if (o->amend) snprintf(label, sizeof(label), "Amend last commit");
    else if (o->file_count) snprintf(label, sizeof(label), "Commit %u file%s to %s", o->file_count, o->file_count == 1 ? "" : "s", branch);
    else snprintf(label, sizeof(label), "Commit to %s", branch);
    const bool enabled = o->can_commit && !o->busy && (m->summary[0] || o->amend);
    ImGui::SetCursorScreenPos(ImVec2(x, dy + sp));
    if (!enabled) ImGui::BeginDisabled();
    ImGui::PushFont(g_fonts.medium, 0.0f);
    theme_primary_push();
    const bool pressed = ImGui::Button(label, ImVec2(iw, commit_button_height()));
    theme_primary_pop();
    ImGui::PopFont();
    if (!enabled) {
        ImGui::EndDisabled();
        if (!o->busy && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            theme_tooltip(!o->can_commit ? "Select the files (or lines) to commit." : "Enter a summary.");
    }
    ImGui::PopID();
    return pressed && enabled;
}
