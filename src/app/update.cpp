// Self-update UI and lifecycle wrapper over libextupdate (0xrsp/sandcat-vcs-gui).
// libextupdate runs its own background worker thread (not Sandcat's task queue) and wakes the main loop with WM_NULL.
#include "app/update.h"
#include "app/app.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/theme.h"
#include "app/version.h"
#include "app/widgets.h"
#include "extup/extup.h"
#include "zc/str.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <windows.h>
#include <atomic>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr const char* UPDATE_OWNER = "0xrsp";
constexpr const char* UPDATE_REPO = "sandcat-vcs-gui";

std::atomic<HWND> s_hwnd{ nullptr };
std::atomic<bool> s_dirty{ false };

bool s_inited;
ExtupStatus s_st;
char s_notes[16384];
char s_prompted_tag[64];        // tag already prompted on startup this session (so "Later" stays dismissed)
char s_schedule_err[256];       // local UI error if extup_schedule fails
bool s_modal_open;
bool s_pending_bg_modal;        // background check found an update while another modal was open
bool s_manual;                  // user clicked "Check for updates": show UP_TO_DATE / DISABLED / ERROR
bool s_download_started;        // user clicked "Update": show progress / READY / download errors
bool s_cancelled_by_user;       // user clicked "Cancel": suppress the resulting EXTUP_ERROR ("cancelled")
bool s_updated_banner;          // dismissible banner for st.updated_to

void on_notify(void*) {
    s_dirty.store(true, std::memory_order_release);
    HWND hwnd = s_hwnd.load(std::memory_order_acquire);
    if (hwnd) PostMessageW(hwnd, WM_NULL, 0, 0);
}

void fmt_bytes(u64 bytes, char* out, u32 cap) {
    if (bytes < 1024ull) snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    else if (bytes < 1024ull * 1024ull) snprintf(out, cap, "%.1f KB", (f64)bytes / 1024.0);
    else if (bytes < 1024ull * 1024ull * 1024ull) snprintf(out, cap, "%.1f MB", (f64)bytes / (1024.0 * 1024.0));
    else snprintf(out, cap, "%.2f GB", (f64)bytes / (1024.0 * 1024.0 * 1024.0));
}

bool github_release_url_ok(const char* url) {
    if (!url || _strnicmp(url, "https://github.com/", 19) != 0) return false;
    for (const char* c = url; *c; ++c)
        if ((u8)*c <= 0x20 || (u8)*c >= 0x7F || *c == '\\') return false;
    return true;
}

bool release_tag_url(const char* tag, char* out, u32 cap) {
    if (!tag || !tag[0]) return false;
    static const char hex[] = "0123456789ABCDEF";
    char enc[200];
    u32 n = 0;
    for (const char* s = tag; *s && n + 4 < sizeof(enc); ++s) {
        const u8 ch = (u8)*s;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '.' || ch == '_' || ch == '~') {
            enc[n++] = (char)ch;
        } else {
            enc[n++] = '%';
            enc[n++] = hex[ch >> 4];
            enc[n++] = hex[ch & 15];
        }
    }
    enc[n] = 0;
    const int r = snprintf(out, cap, "https://github.com/%s/%s/releases/tag/%s", UPDATE_OWNER, UPDATE_REPO, enc);
    return r > 0 && (u32)r < cap;
}

const char* modal_title(u8 state) {
    switch (state) {
        case EXTUP_CHECKING: return "Checking for updates";
        case EXTUP_AVAILABLE: return "Update available";
        case EXTUP_DOWNLOADING: return "Downloading update";
        case EXTUP_READY: return "Update ready";
        case EXTUP_UP_TO_DATE: return "Up to date";
        case EXTUP_DISABLED: return "Updates unavailable";
        case EXTUP_ERROR: return "Update failed";
        default: return "Check for updates";
    }
}

void draw_progress_bar(f32 frac) {
    const f32 bar_h = ui_px(8);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const f32 w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + bar_h), ui_col(g_pal.container_highest), bar_h * 0.5f);
    if (frac >= 0.0f) {
        const f32 f = frac > 1.0f ? 1.0f : frac;
        if (f > 0.0f) dl->AddRectFilled(p, ImVec2(p.x + fmaxf(w * f, bar_h), p.y + bar_h), ui_col(g_pal.primary), bar_h * 0.5f);
    } else {
        const f32 t = (f32)fmod(ImGui::GetTime() * 0.8, 1.0), seg = w * 0.30f, x0 = p.x - seg + (w + seg) * t;
        dl->AddRectFilled(ImVec2(fmaxf(x0, p.x), p.y), ImVec2(fminf(x0 + seg, p.x + w), p.y + bar_h), ui_col(g_pal.primary), bar_h * 0.5f);
    }
    ImGui::Dummy(ImVec2(w, bar_h));
}

void draw_release_notes() {
    if (!s_notes[0]) return;
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ui_form_label("Release notes");
    u32 lines = 1;
    for (const char* p = s_notes; *p; ++p)
        if (*p == '\n') ++lines;
    const f32 lh = ImGui::GetTextLineHeight();
    const f32 h = fminf(fmaxf(lh * (f32)lines + ImGui::GetStyle().FramePadding.y * 2.0f + ui_px(4), ui_px(64)), ui_px(180));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, theme_mix(g_pal.card, g_pal.on_surface, 0.04f));
    ImGui::InputTextMultiline("##notes", s_notes, sizeof(s_notes), ImVec2(-FLT_MIN, h),
                              ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);
    ImGui::PopStyleColor();
}

}  // namespace

bool update_init() {
    ExtupConfig cfg = {};
    cfg.owner = UPDATE_OWNER;
    cfg.repo = UPDATE_REPO;
    cfg.current_version = LW_VERSION_STR;
    cfg.user_agent = "Sandcat/" LW_VERSION_STR;
    cfg.skip_tag = g_settings.update_skip_tag[0] ? g_settings.update_skip_tag : nullptr;
    cfg.notify = on_notify;

    const u8 res = extup_init(&cfg);
    s_inited = true;
    s_dirty.store(false, std::memory_order_release);
    if (res == EXTUP_INIT_EXIT) return true;

    extup_status(&s_st);
    s_updated_banner = s_st.updated_to[0] != 0;
    return false;
}

void update_ui_init(void* hwnd, bool allow_auto_check) {
    s_hwnd.store((HWND)hwnd, std::memory_order_release);
    if (!s_inited || !allow_auto_check || !g_settings.check_updates) return;
    if (s_st.state == EXTUP_DISABLED) return;
    s_manual = false;
    s_download_started = false;
    s_cancelled_by_user = false;
    extup_check(0);
}

void update_ui_shutdown() {
    s_hwnd.store(nullptr, std::memory_order_release);
}

void update_shutdown() {
    if (!s_inited) return;
    s_inited = false;
    char err[512] = {};
    if (!extup_shutdown(err, sizeof(err)) && err[0]) {
        wchar_t werr[512];
        if (wide_from_utf8(werr, ARRAY_COUNT(werr), err))
            MessageBoxW(nullptr, werr, L"Sandcat Update", MB_ICONWARNING | MB_OK);
    }
}

bool update_poll() {
    if (!s_inited) return false;
    if (!s_dirty.exchange(false, std::memory_order_acq_rel)) return false;

    const u8 prev = s_st.state;
    extup_status(&s_st);

    if (s_st.state == EXTUP_AVAILABLE) {
        extup_release_notes(s_notes, sizeof(s_notes));
        if (s_manual) {
            s_modal_open = true;
        } else if (prev != EXTUP_AVAILABLE && strcmp(s_prompted_tag, s_st.tag) != 0 &&
                   !(g_settings.update_skip_tag[0] && strcmp(g_settings.update_skip_tag, s_st.tag) == 0)) {
            s_pending_bg_modal = true;
            snprintf(s_prompted_tag, sizeof(s_prompted_tag), "%s", s_st.tag);
        }
    } else if (s_st.state == EXTUP_READY) {
        s_schedule_err[0] = 0;
        if (s_download_started) s_modal_open = true;
    } else if (s_st.state == EXTUP_ERROR) {
        if (s_cancelled_by_user) {
            s_cancelled_by_user = false;
            s_manual = false;
            s_download_started = false;
            s_modal_open = false;
        } else if (s_manual || s_download_started) {
            s_modal_open = true;
        }
    } else if (s_st.state == EXTUP_UP_TO_DATE || s_st.state == EXTUP_DISABLED) {
        if (s_manual) s_modal_open = true;
    }
    return true;
}

bool update_busy() {
    if (!s_inited || !s_modal_open) return false;
    return s_st.state == EXTUP_CHECKING || (s_st.state == EXTUP_DOWNLOADING && s_st.download_bytes == 0);
}

void update_check_now() {
    s_schedule_err[0] = 0;
    s_pending_bg_modal = false;
    if (!s_inited) {
        s_st = {};
        s_st.state = EXTUP_DISABLED;
        snprintf(s_st.error, sizeof(s_st.error), "Updates are disabled in this run.");
        s_manual = true;
        s_modal_open = true;
        return;
    }
    extup_status(&s_st);
    s_manual = true;
    s_cancelled_by_user = false;
    if (s_st.state == EXTUP_CHECKING || s_st.state == EXTUP_DOWNLOADING || s_st.state == EXTUP_READY ||
        s_st.state == EXTUP_DISABLED) {
        s_modal_open = true;
        return;
    }
    s_modal_open = true;
    extup_check(EXTUP_CHECK_IGNORE_SKIP);
    extup_status(&s_st);
}

void update_set_skip_tag(const char* tag) {
    strncpy_s(g_settings.update_skip_tag, tag ? tag : "", _TRUNCATE);
    settings_dirty();
    if (s_inited) {
        extup_set_skip_tag(g_settings.update_skip_tag[0] ? g_settings.update_skip_tag : nullptr);
        extup_status(&s_st);
    }
}

void update_banners() {
    if (!s_updated_banner || !s_st.updated_to[0]) return;
    char text[160];
    snprintf(text, sizeof(text), "Sandcat was updated to %s.", s_st.updated_to);
    static const char* const actions[] = { "Release notes" };
    const i32 r = ui_banner("##updated_to", BANNER_SUCCESS, text, actions, 1, true);
    if (r == 0) {
        char url[384];
        if (release_tag_url(s_st.updated_to, url, sizeof(url))) app_open_url(url);
        s_updated_banner = false;
    } else if (r == BANNER_CLOSE) {
        s_updated_banner = false;
    }
}

void update_status_summary(char* buf, u32 cap) {
    if (!buf || !cap) return;
    buf[0] = 0;
    if (!s_inited) return;
    if (s_st.state == EXTUP_READY && s_st.scheduled == EXTUP_APPLY_AT_NEXT_START)
        snprintf(buf, cap, "Update %s is downloaded and will be applied on next start.", s_st.tag);
    else if (s_st.state == EXTUP_READY)
        snprintf(buf, cap, "Update %s is downloaded and ready to install.", s_st.tag);
    else if (s_st.state == EXTUP_DOWNLOADING)
        snprintf(buf, cap, "Downloading update %s...", s_st.tag);
    else if (s_st.state == EXTUP_AVAILABLE)
        snprintf(buf, cap, "Update %s is available.", s_st.tag);
    else if (s_st.state == EXTUP_DISABLED && s_st.error[0])
        snprintf(buf, cap, "%s", s_st.error);
}

void update_draw_dialog() {
    if (s_pending_bg_modal && !s_modal_open && !ImGui::GetTopMostPopupModal()) {
        s_pending_bg_modal = false;
        s_modal_open = true;
    }
    if (!s_modal_open) return;

    char title[128];
    snprintf(title, sizeof(title), "%s##update", modal_title(s_st.state));
    if (!ui_modal_begin("##update", title, &s_modal_open, ui_px(480))) {
        if (!s_modal_open) s_manual = false;
        return;
    }

    ImGui::PushTextWrapPos(0.0f);
    switch (s_st.state) {
        case EXTUP_CHECKING: {
            ui_spinner(ImGui::GetTextLineHeight());
            ImGui::SameLine();
            ImGui::TextUnformatted("Checking for a new version of Sandcat...");
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "Cancel" };
            if (ui_modal_buttons(buttons, 1, -1, 0) == 0) {
                s_cancelled_by_user = true;
                s_manual = false;
                extup_cancel();
            }
            break;
        }
        case EXTUP_AVAILABLE: {
            ImGui::PushFont(g_fonts.medium, 0.0f);
            if (s_st.name[0] && strcmp(s_st.name, s_st.tag) != 0)
                ImGui::Text("Sandcat %s (%s) is available", s_st.tag, s_st.name);
            else
                ImGui::Text("Sandcat %s is available", s_st.tag);
            ImGui::PopFont();

            char sz[48], detail[256];
            fmt_bytes(s_st.download_bytes, sz, sizeof(sz));
            if (s_st.files_removed)
                snprintf(detail, sizeof(detail), "Current version: " LW_VERSION_STR "  \xC2\xB7  %u %s (%s), %u removed",
                         s_st.files_changed, s_st.files_changed == 1 ? "file" : "files", sz, s_st.files_removed);
            else
                snprintf(detail, sizeof(detail), "Current version: " LW_VERSION_STR "  \xC2\xB7  %u %s (%s)",
                         s_st.files_changed, s_st.files_changed == 1 ? "file" : "files", sz);
            ImGui::TextColored(g_pal.on_surface_variant, "%s", detail);

            if (github_release_url_ok(s_st.url)) {
                if (ImGui::TextLink("View release on GitHub")) app_open_url(s_st.url);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) theme_tooltip("%s", s_st.url);
            }
            ImGui::PopTextWrapPos();
            draw_release_notes();

            static const char* const buttons[] = { "Later", "Skip version", "Update" };
            const i32 b = ui_modal_buttons(buttons, 3, 2, 0, true, false, 1u << 2);
            if (b == 1) {
                s_manual = false;
                update_set_skip_tag(s_st.tag);
            } else if (b == 2) {
                if (g_settings.update_skip_tag[0] && strcmp(g_settings.update_skip_tag, s_st.tag) == 0)
                    update_set_skip_tag(nullptr);
                s_download_started = true;
                s_cancelled_by_user = false;
                extup_download();
                extup_status(&s_st);
            } else if (b == 0) {
                s_manual = false;
            }
            break;
        }
        case EXTUP_DOWNLOADING: {
            ImGui::Text("Downloading Sandcat %s...", s_st.tag[0] ? s_st.tag : "update");
            ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
            const f32 frac = s_st.download_bytes > 0 ? (f32)((f64)s_st.done_bytes / (f64)s_st.download_bytes) : -1.0f;
            draw_progress_bar(frac);
            if (s_st.download_bytes > 0) {
                char done[48], total[48];
                fmt_bytes(s_st.done_bytes, done, sizeof(done));
                fmt_bytes(s_st.download_bytes, total, sizeof(total));
                const u32 pct = (u32)(s_st.done_bytes >= s_st.download_bytes ? 100 : (s_st.done_bytes * 100ull) / s_st.download_bytes);
                ImGui::TextColored(g_pal.on_surface_variant, "%s / %s (%u%%)", done, total, pct);
            } else {
                ImGui::TextColored(g_pal.on_surface_variant, "Starting download...");
            }
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "Cancel" };
            if (ui_modal_buttons(buttons, 1, -1, 0) == 0) {
                s_cancelled_by_user = true;
                s_download_started = false;
                s_manual = false;
                extup_cancel();
            }
            break;
        }
        case EXTUP_READY: {
            char msg[192];
            snprintf(msg, sizeof(msg), "Sandcat %s has been downloaded and verified.", s_st.tag);
            ui_form_note(BANNER_SUCCESS, msg);
            ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
            ui_form_hint("Restart now to apply the update immediately, or choose On next start to apply it the next time you open Sandcat.");
            if (s_schedule_err[0]) {
                ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
                ui_form_note(BANNER_ERROR, s_schedule_err);
            }
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "On next start", "Restart now" };
            const i32 b = ui_modal_buttons(buttons, 2, 1, -1, true, false, 1u << 1);
            if (b == 0) {
                if (extup_schedule(EXTUP_APPLY_AT_NEXT_START)) {
                    extup_status(&s_st);
                    s_download_started = false;
                    s_manual = false;
                } else {
                    snprintf(s_schedule_err, sizeof(s_schedule_err), "Could not schedule the update for the next start.");
                    s_modal_open = true;
                }
            } else if (b == 1) {
                if (extup_schedule(EXTUP_APPLY_AT_EXIT_RELAUNCH)) {
                    s_modal_open = false;
                    s_download_started = false;
                    s_manual = false;
                    g_app.quit = true;
                } else {
                    snprintf(s_schedule_err, sizeof(s_schedule_err), "Could not schedule the update for restart.");
                }
            }
            break;
        }
        case EXTUP_UP_TO_DATE: {
            ui_form_note(BANNER_SUCCESS, "You are running the latest version of Sandcat (" LW_VERSION_STR ").");
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "Close" };
            if (ui_modal_buttons(buttons, 1, 0, 0) == 0) s_manual = false;
            break;
        }
        case EXTUP_DISABLED: {
            ui_form_note(BANNER_INFO, s_st.error[0] ? s_st.error : "Automatic updates are disabled for this build.");
            ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
            ui_form_hint("Current version: " LW_VERSION_STR);
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "Close" };
            if (ui_modal_buttons(buttons, 1, 0, 0) == 0) s_manual = false;
            break;
        }
        case EXTUP_ERROR: {
            ui_form_note(BANNER_ERROR, s_st.error[0] ? s_st.error : "Could not check for updates.");
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "Close", "Try again" };
            const i32 b = ui_modal_buttons(buttons, 2, 1, 0, true, false, 1u << 1);
            if (b == 0) {
                s_manual = false;
                s_download_started = false;
            } else if (b == 1) {
                s_manual = true;
                s_download_started = false;
                s_cancelled_by_user = false;
                extup_check(EXTUP_CHECK_IGNORE_SKIP);
                extup_status(&s_st);
            }
            break;
        }
        default: {
            ImGui::PopTextWrapPos();
            static const char* const buttons[] = { "Close" };
            ui_modal_buttons(buttons, 1, 0, 0);
            break;
        }
    }
    ui_modal_end();
    if (!s_modal_open) s_manual = false;
}
