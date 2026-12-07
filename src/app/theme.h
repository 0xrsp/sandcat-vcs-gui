#pragma once
// Theme ported from ez-pc-bench (src/app/theme.*): plain Dark / Light (neutral grays, one blue accent), Inter +
// Cascadia Mono, 1 px outlined controls, small radii. One static table in theme.cpp; each row maps its colors onto
// the palette roles below. Diff colors (g_diffc) and file status badge colors (g_badge) are derived from the same
// rows, so both themes color diffs consistently.
#include "zc/types.h"
#include "ce/highlight.h"
#include "imgui.h"

struct ThemeFonts {
    ImFont* regular;    // Inter Regular (body)
    ImFont* medium;     // Inter Medium (titles, buttons)
    ImFont* mono;       // Cascadia Mono (diffs, git messages), falls back to Consolas / Inter
};
extern ThemeFonts g_fonts;

constexpr u32 THEME_SERIES = 9;     // accent hues per theme (a few badge colors)

// Color roles of the current theme.
struct Palette {
    ImVec4 page;                    // dockspace / menu background
    ImVec4 card;                    // panels
    ImVec4 container, container_high, container_highest;
    ImVec4 on_surface, on_surface_variant;
    ImVec4 outline, outline_variant;
    ImVec4 group_title;
    ImVec4 primary, on_primary, primary_container, on_primary_container;          // actions, focus
    ImVec4 secondary, on_secondary, secondary_container, on_secondary_container;  // selection
    ImVec4 ok, error, warn, warn_container, on_warn_container;
    ImVec4 heat_lo, heat_hi;
    u32 series[THEME_SERIES];       // 0xRRGGBB
};
extern Palette g_pal;

// Diff view colors (ImU32), rebuilt with the style from the theme row (ok = added, error = removed, primary =
// hunks / selection), so every scheme reads the same way.
struct DiffColors {
    ImU32 text, dim, faint;         // line text, line numbers, markers (CRLF, no newline at end of file)
    ImU32 gutter_bg, gutter_line;   // number columns of context lines, gutter / text divider
    ImU32 add_bg, add_gutter, add_emph, add_sign, add_bg_off;   // added line: text bg, gutter, changed words, "+", unselected
    ImU32 del_bg, del_gutter, del_emph, del_sign, del_bg_off;
    ImU32 hunk_bg, hunk_text;       // "@@ -a,b +c,d @@" rows
    ImU32 sel_marker;               // bar on lines included in a partial commit
    ImU32 hover_gutter;             // gutter under the mouse (selectable diffs)
    ImU32 text_sel_bg;              // mouse text selection
    ImU32 filler_bg;                // split view: no line on this side
    ImU32 syntax[HL_CLASS_COUNT];   // line text by ce/highlight.h HlClass (same hues as libcodeedit's editor canvas)
};
extern DiffColors g_diffc;

// File status badges (Changes / History file lists). The first eight match DiffFileStatus (git/diff.h).
enum BadgeKind : u8 {
    BADGE_MODIFIED, BADGE_ADDED, BADGE_DELETED, BADGE_RENAMED, BADGE_COPIED, BADGE_TYPECHANGE, BADGE_UNTRACKED,
    BADGE_CONFLICTED, BADGE_IGNORED, BADGE_COUNT
};
struct BadgeColors {
    ImU32 fg[BADGE_COUNT];          // glyph + outline
    ImU32 bg[BADGE_COUNT];          // faint fill
};
extern BadgeColors g_badge;

void theme_load_fonts();                    // Inter from the exe's resources (Segoe UI fallback), Cascadia Mono
void theme_apply_style(f32 dpi_scale);      // uses the current theme

// Theme choice: follow Windows' app mode (Dark or Light), Dark, Light. Saved in the ini by id ("system", "dark",
// "light"); an unknown id (e.g. a removed named theme) means "system".
enum ThemeMode : u8 { THEME_SYSTEM, THEME_DARK, THEME_LIGHT, THEME_COUNT };
const char* theme_name(ThemeMode t);        // "Follow system", "Dark", "Light"
const char* theme_id(ThemeMode t);          // "system", "dark", "light"
ThemeMode theme_find(const char* id);       // by id, case-insensitive; THEME_SYSTEM when unknown
bool theme_is_dark();                       // the effective theme: title bar mode
ThemeMode theme_mode();
void theme_set_mode(ThemeMode mode);        // takes effect between frames (theme_take_change)
void theme_system_changed();                // call on WM_SETTINGCHANGE "ImmersiveColorSet"
bool theme_take_change();                   // true once after the effective theme changed
void theme_bg_rgb(f32 out[3]);              // page color (window clear / title bar)
void theme_text_rgb(f32 out[3]);            // body text color (title bar text)

ImVec4 theme_mix(ImVec4 a, ImVec4 b, f32 t);    // a + (b - a) * t, alpha too
ImU32 theme_mix_u32(ImVec4 a, ImVec4 b, f32 t);

f32 theme_font_size(f32 mult);              // base font size * mult, snapped to whole pixels
f32 theme_scale();                          // DPI scale of the last theme_apply_style

// ---- density metrics ------------------------------------------------------------------------------------
// One place for the sizes the panes share (DESIGN.md §10 "density"). All are whole pixels for the current DPI *
// zoom; the values in comments are at 100 %. Names are stable: the layout (layout.*, toolbar, nav, status bar) and
// the views size their strips with them instead of their own constants.
constexpr f32 THEME_BODY_PX = 14.0f;        // body text (Inter) at 100 %
constexpr f32 THEME_MONO_MULT = 1.0f;       // diffs / git messages: Cascadia Mono at body size (14 px)
f32 theme_px(f32 v);                        // v (100 % pixels) * DPI * zoom, rounded (= ui_px)
f32 theme_mono_size();                      // PushFont(g_fonts.mono, theme_mono_size())
f32 theme_text_height();                    // body line height: 14
f32 theme_frame_height();                   // one control (input, button, toggle): 22
f32 theme_row_height();                     // list rows (files, commits, branches, nav items): 23
f32 theme_header_height();                  // pane header strips (diff header, list header, detail toolbar): 28
f32 theme_toolbar_height();                 // the main action toolbar: 33
f32 theme_tab_height();                     // tab strips (Changes / History, compare tabs): 27
f32 theme_banner_height();                  // one-line banners / note strips: 26
f32 theme_statusbar_height();               // status bar: 24
f32 theme_section_pad();                    // horizontal inset of pane content (rows, headers, boxes): 9
f32 theme_gap();                            // gap between controls on one row: 7
f32 theme_icon_size();                      // inline icons in rows and strips: 14
f32 theme_int_input_width(u32 digits);      // an InputInt with its - / + buttons that shows `digits` digits

bool theme_button_primary(const char* label);   // filled primary
// Colors (+ alpha) of a filled primary button for the next ImGui::Button; inside BeginDisabled a muted, readable
// variant instead of the faded primary. Always pair with theme_primary_pop().
void theme_primary_push();
void theme_primary_pop();
ImVec4 theme_primary_text();                    // its text color (icons drawn on top of it)
bool theme_button(const char* label);           // outlined
void theme_progress(f32 fraction, f32 height, f32 width = -FLT_MIN);  // linear indicator
// One warning banner, one line per warning.
void theme_warnings(const char* const* lines, u32 count);
ImU32 theme_heat(f32 t);                        // 0 = low (green) .. 1 = high (red)
// Tooltips: every tooltip goes through these (not ImGui::SetTooltip / BeginTooltip) so they share the roomier
// padding, line spacing and wrap width. theme_tooltip replaces any tooltip shown this frame (as SetTooltip); one
// line per '\n'. theme_tooltip_begin / _end wrap custom content (as BeginTooltip / EndTooltip).
void theme_tooltip(const char* fmt, ...) IM_FMTARGS(1);
void theme_tooltip_begin();
void theme_tooltip_end();
// Wrapped tooltip for the item just drawn (also when it is disabled), after a short hover delay.
void theme_help(const char* text);
// ImGui::TableHeadersRow, a little taller and with dim labels; no hover fill unless the table is sortable.
void theme_table_headers();
// Toolbar row controls (one frame tall): a plain button, an on / off button (filled while on), and a segmented
// switch between `count` labels (true when *sel changed).
bool theme_tool_button(const char* label);
bool theme_tool_toggle(const char* label, bool* v);
f32 theme_tool_button_width(const char* label);    // width of theme_tool_button / theme_tool_toggle (current font)
f32 theme_button_width(const char* label);         // width of theme_button / theme_button_primary
bool theme_segmented(const char* id, const char* const* labels, u32 count, u32* sel);
// Titled, outlined section (1 px frame with the title on its top line). Always pair with theme_group_end().
void theme_group_begin(const char* title, f32 width = 0.0f);
void theme_group_end();
