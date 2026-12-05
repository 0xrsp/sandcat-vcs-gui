#include "app/modal.h"
#include "app/dev_script.h"
#include "app/repo.h"
#include "app/widgets.h"
#include "imgui_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {
struct ModalFrame {
    bool* open;
    bool keys_used;                 // Enter / Esc taken by ui_modal_buttons
};
}  // namespace
static ModalFrame s_stack[4];
static u32 s_depth;

static f32 modal_pad_x() { return ui_px(12); }

bool ui_modal_begin(const char* id, const char* title, bool* open, f32 width) {
    const bool is_open = ImGui::IsPopupOpen(id);
    if (*open && !is_open) ImGui::OpenPopup(id);
    if (!*open && !is_open) return false;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.45f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, vp->WorkSize.y * 0.9f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(modal_pad_x(), ui_px(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui_px(5));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    // Dark themes: the dialog is a step lighter than the page so it stands out over the dimmed window.
    ImGui::PushStyleColor(ImGuiCol_PopupBg, theme_is_dark() ? g_pal.container : g_pal.card);
    ImGui::PushStyleColor(ImGuiCol_Border, theme_is_dark() ? g_pal.outline : g_pal.outline_variant);
    const bool visible = ImGui::BeginPopupModal(id, nullptr,
                                                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    if (!visible) {
        *open = false;
        return false;
    }
    if (!*open) {           // closed by the caller
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return false;
    }
    dev_note_dialog(title);
    // Title row with a close x, then a full-width rule.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 th = ImGui::GetTextLineHeight();
    ImGui::TextUnformatted(title, strstr(title, "##"));
    ImGui::PopFont();
    const f32 xs = floorf(th + ui_px(4)), ty = ImGui::GetItemRectMin().y;
    ImGui::SetCursorScreenPos(ImVec2(wp.x + ws.x - ui_px(6) - xs, floorf(ty + (th - xs) * 0.5f)));
    if (ImGui::InvisibleButton("##close", ImVec2(xs, xs))) *open = false;
    const bool hov = ImGui::IsItemHovered();
    if (hov) dl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui_col(theme_mix(g_pal.card, g_pal.on_surface, 0.08f)), ui_px(3));
    const ImVec2 xc((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
    ui_icon(dl, ICON_X, ImVec2(floorf(xc.x), floorf(xc.y)), ui_px(10), ui_col(hov ? g_pal.on_surface : g_pal.on_surface_variant));
    const f32 ry = floorf(ty + th + ui_px(6));
    dl->AddRectFilled(ImVec2(wp.x, ry), ImVec2(wp.x + ws.x, ry + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::SetCursorScreenPos(ImVec2(wp.x + modal_pad_x(), ry + ui_px(8)));
    if (s_depth < ARRAY_COUNT(s_stack)) s_stack[s_depth] = { open, false };
    ++s_depth;
    if (!*open) ImGui::CloseCurrentPopup();
    return true;
}

i32 ui_modal_buttons(const char* const* labels, u32 count, i32 default_btn, i32 cancel_btn, bool default_enabled, bool danger,
                     u32 keep_open_mask) {
    ModalFrame* fr = s_depth && s_depth <= ARRAY_COUNT(s_stack) ? &s_stack[s_depth - 1] : nullptr;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImGui::Dummy(ImVec2(0.0f, ui_px(3)));
    const f32 ry = ImGui::GetCursorScreenPos().y;
    dl->AddRectFilled(ImVec2(wp.x, ry), ImVec2(wp.x + ws.x, ry + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));

    const f32 gap = ui_px(6), h = floorf(ImGui::GetFrameHeight() + ui_px(2));
    ImGui::PushFont(g_fonts.medium, 0.0f);
    f32 total = 0.0f;
    f32 widths[8];
    if (count > 8) count = 8;
    for (u32 i = 0; i < count; ++i) {
        widths[i] = fmaxf(floorf(ImGui::CalcTextSize(labels[i], nullptr, true).x + ui_px(20)), ui_px(68));
        total += widths[i] + (i ? gap : 0.0f);
    }
    const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    f32 x = right - total;
    const f32 y = ImGui::GetCursorScreenPos().y;
    i32 pressed = -1;
    for (u32 i = 0; i < count; ++i) {
        const bool def = (i32)i == default_btn;
        const ImVec4 fill = danger ? g_pal.error : g_pal.primary;
        const ImVec4 on = danger ? g_pal.card : g_pal.on_primary;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        if (def && !default_enabled) ImGui::BeginDisabled();
        const bool themed = def && (!danger || !default_enabled);     // filled primary, readable when disabled
        if (themed) {
            theme_primary_push();
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, def ? fill : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, def ? theme_mix(fill, on, 0.10f) : theme_mix(g_pal.card, g_pal.on_surface, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, def ? theme_mix(fill, on, 0.18f) : theme_mix(g_pal.card, g_pal.on_surface, 0.14f));
            ImGui::PushStyleColor(ImGuiCol_Text, def ? on : g_pal.on_surface);
            ImGui::PushStyleColor(ImGuiCol_Border, def ? fill : g_pal.outline);
        }
        ImGui::PushID((int)i);
        if (ImGui::Button(labels[i], ImVec2(widths[i], h))) pressed = (i32)i;
        ImGui::PopID();
        if (themed) theme_primary_pop();
        else ImGui::PopStyleColor(5);
        if (def && !default_enabled) ImGui::EndDisabled();
        x += widths[i] + gap;
    }
    ImGui::PopFont();
    if (pressed < 0 && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
        const bool multiline = ImGui::GetIO().WantTextInput && ImGui::GetInputTextState(ImGui::GetActiveID()) &&
                               (ImGui::GetInputTextState(ImGui::GetActiveID())->Flags & ImGuiInputTextFlags_Multiline);
        if (default_btn >= 0 && default_enabled && !multiline &&
            (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
            pressed = default_btn;
        else if (cancel_btn >= 0 && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            pressed = cancel_btn;
        if (fr && pressed >= 0) fr->keys_used = true;
    }
    if (pressed >= 0 && !(keep_open_mask & (1u << pressed)) && fr) {
        *fr->open = false;
        ImGui::CloseCurrentPopup();
    }
    return pressed;
}

void ui_modal_end() {
    if (s_depth) {
        --s_depth;
        if (s_depth < ARRAY_COUNT(s_stack)) {
            ModalFrame* fr = &s_stack[s_depth];
            if (!fr->keys_used && *fr->open && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                *fr->open = false;
                ImGui::CloseCurrentPopup();
            }
        }
    }
    ImGui::EndPopup();
}

i32 ui_modal(const char* id, bool* open, const UiModal* m) {
    i32 r = -1;
    if (ui_modal_begin(id, m->title, open, ui_px(m->width > 0.0f ? m->width : 420.0f))) {
        if (m->body) m->body(m->user);
        r = ui_modal_buttons(m->buttons, m->button_count, m->default_btn, m->cancel_btn, m->default_enabled, m->danger);
        ui_modal_end();
    }
    return r;
}

// ---- repository binding ----------------------------------------------------------------------------------

void ui_repo_bind_path(UiRepoBind* b, const char* path) { snprintf(b->path, sizeof(b->path), "%s", path ? path : ""); }

void ui_repo_bind(UiRepoBind* b) { ui_repo_bind_path(b, repo_path()); }

bool ui_repo_bound(const UiRepoBind* b) {
    const char* cur = repo_path();
    return !_stricmp(b->path, cur ? cur : "");
}

bool ui_repo_keep(const UiRepoBind* b, bool* open) {
    if (!*open || ui_repo_bound(b)) return true;
    *open = false;
    return false;
}

// ---- error dialog ----------------------------------------------------------------------------------------

namespace {
struct UiErrorEntry {
    char title[128];
    char command[1536];
    char message[4096];
};
}  // namespace
static UiErrorEntry s_errors[4];
static u32 s_error_count;
static bool s_error_open;

void ui_error_show(const char* title, const char* message, const char* command) {
    if (s_error_count == ARRAY_COUNT(s_errors)) s_error_count--;     // keep the first ones, replace the newest
    UiErrorEntry* e = &s_errors[s_error_count++];
    dev_note_error(title, message);
    snprintf(e->title, sizeof(e->title), "%s", title && title[0] ? title : "Error");
    // A command that doesn't fit is left out: cut short, a quoted name could lose its closing quote.
    if (!command || strlen(command) >= sizeof(e->command)) e->command[0] = 0;
    else snprintf(e->command, sizeof(e->command), "%s", command);
    snprintf(e->message, sizeof(e->message), "%s", message && message[0] ? message : "(no message)");
}

bool ui_errors_pending() { return s_error_count > 0; }

void ui_errors_draw() {
    if (!s_error_count) return;
    if (!s_error_open && !ImGui::IsPopupOpen("##error")) s_error_open = true;
    UiErrorEntry* e = &s_errors[0];
    char title[160];
    snprintf(title, sizeof(title), "%s##error", e->title);
    if (!ui_modal_begin("##error", title, &s_error_open, ui_px(540))) {
        if (!s_error_open) {      // dismissed: next one
            memmove(&s_errors[0], &s_errors[1], (s_error_count - 1) * sizeof(UiErrorEntry));
            --s_error_count;
        }
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const f32 is = ui_px(15);
    ui_icon(dl, ICON_ERROR, ImVec2(floorf(p.x + is * 0.5f), floorf(p.y + ImGui::GetTextLineHeight() * 0.5f)), is, ui_col(g_pal.error));
    ImGui::SetCursorScreenPos(ImVec2(p.x + is + ui_px(6), p.y));
    ImGui::PushTextWrapPos(0.0f);
    if (e->command[0]) {
        ImGui::TextUnformatted("This command failed:");
        ImGui::PushFont(g_fonts.mono, theme_mono_size());
        ImGui::SetCursorScreenPos(ImVec2(p.x + is + ui_px(6), ImGui::GetCursorScreenPos().y));
        ImGui::TextColored(g_pal.on_surface_variant, "%s", e->command);
        ImGui::PopFont();
    } else {
        ImGui::TextUnformatted("The operation failed with this message:");
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    // Read-only multi-line input: selectable, scrollable, monospace.
    ImGui::PushFont(g_fonts.mono, theme_mono_size());
    // Height from the message: its lines, long ones counted as wrapped at the box's width, 3..14 rows.
    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 cw = fmaxf(ImGui::CalcTextSize("0").x, 1.0f);
    const u32 per_row = (u32)fmaxf((ImGui::GetContentRegionAvail().x - st.FramePadding.x * 2.0f - st.ScrollbarSize) / cw, 20.0f);
    u32 rows = 0;
    for (const char *p = e->message, *nl; *p; p = nl ? nl + 1 : p + strlen(p)) {
        nl = strchr(p, '\n');
        const u32 len = nl ? (u32)(nl - p) : (u32)strlen(p);
        rows += 1 + (len ? (len - 1) / per_row : 0);
        if (!nl) break;
    }
    rows = rows < 3 ? 3 : rows > 14 ? 14 : rows;
    const f32 h = ImGui::GetTextLineHeight() * (f32)rows + ImGui::GetStyle().FramePadding.y * 2.0f;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, theme_mix(g_pal.card, g_pal.on_surface, 0.04f));
    ImGui::InputTextMultiline("##msg", e->message, sizeof(e->message), ImVec2(-FLT_MIN, h),
                              ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    static const char* const buttons[] = { "Copy", "Close" };
    if (ui_modal_buttons(buttons, 2, 1, 1, true, false, 1u << 0) == 0) {
        char all[sizeof(e->command) + sizeof(e->message) + 2];
        snprintf(all, sizeof(all), "%s%s%s", e->command, e->command[0] ? "\n" : "", e->message);
        ImGui::SetClipboardText(all);
    }
    ui_modal_end();
}
