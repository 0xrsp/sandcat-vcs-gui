// Scripted GUI input (dev_script.h): the step list, input injection between frames, click-by-label through ImGui's
// test-engine item hooks, waits, and the per-frame notes (banners, dialogs, errors) the state dump reads.
// The state dump / conditions are in dev_script_state.cpp, the named actions in dev_script_actions.cpp.
#include "app/dev_script.h"
#include "app/dev_script_internal.h"
#include "app/app.h"
#include "app/hotkeys.h"
#include "app/repo.h"
#include "app/tasks.h"
#include "app/ui.h"
#include "app/views.h"
#include "core/file.h"
#include "core/timer.h"
#include "core/vec.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool g_dev_script_on;

namespace {
struct DevItem {
    ImGuiID id;
    u32 label;                  // offset into DevFrame.text, ~0u = none
    u16 depth;                  // popups being drawn around it (0 = main window)
    bool disabled;
    bool aliased;               // the label came from dev_item_label (kept over ImGui's own)
    ImVec2 center;              // of its rectangle (hover:)
};
// What one frame drew: clickable items, banners, dialog titles (strings in `text`).
struct DevFrame {
    Vec<DevItem> items;
    Vec<char> text;
    Vec<u32> banners, dialogs;
};
struct DevActionEntry {
    const char* name;
    DevActionFn fn;
};
struct DevScript {
    bool loaded, quit;
    int exit_code;
    Vec<char> text;             // decoded steps, NUL-separated
    Vec<u32> steps;             // offsets into text
    u32 cur;                    // current step
    bool step_started;
    u32 step_frame;             // frame the current step started in
    f64 step_time;
    u32 frame;
    f64 deadline;
    int held_chord;             // pressed last frame, released this one
    u32 settle;                 // frames to let pass before the next step
    u32 idle_frames;
    f64 last_busy;
    wchar_t shot[1024];
    bool shot_ready;
    u32 click_misses;           // frames a click target was missing (for the message)
};
}  // namespace

static DevScript s_s;
static DevFrame s_frames[2];
static u32 s_cur;                       // frame being drawn; 1 - s_cur = the last complete frame
static char s_alias[512];               // dev_item_label for the next item
static Vec<char> s_errors_text;         // every error dialog of the run ("title: message"), NUL-separated
static Vec<u32> s_errors;
static DevActionEntry s_actions[128];
static u32 s_action_count;
static char s_fail[2048];
static Vec<char> s_clipboard;           // ImGui's clipboard while scripting (never the user's)

// ---- logging -------------------------------------------------------------------------------------------------------

void dev_script_log(const char* fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    DWORD written = 0;
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, line, (DWORD)n, &written, nullptr);
    line[n - 1] = 0;
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
}

u8 dev_fail(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_fail, sizeof(s_fail), fmt, ap);
    va_end(ap);
    return DEV_FAIL;
}

void dev_action_register(const char* name, DevActionFn fn) {
    if (s_action_count < ARRAY_COUNT(s_actions)) s_actions[s_action_count++] = { name, fn };
}

// ---- per-frame notes + ImGui item hooks ---------------------------------------------------------------------------------

static u32 add_text(Vec<char>* t, const char* s, u32 len) {
    const u32 off = t->count;
    vec_reserve(t, t->count + len + 1);
    if (t->cap < t->count + len + 1) return ~0u;
    memcpy(t->data + t->count, s, len);
    t->count += len;
    t->data[t->count++] = 0;
    return off;
}
static u32 add_str(Vec<char>* t, const char* s) { return add_text(t, s, (u32)strlen(s)); }

static void frame_clear(DevFrame* f) {
    f->items.count = f->text.count = f->banners.count = f->dialogs.count = 0;
}

static DevFrame* cur_frame() { return &s_frames[s_cur]; }
static const DevFrame* last_frame() { return &s_frames[1 - s_cur]; }

void dev_item_label_set(const char* label) { snprintf(s_alias, sizeof(s_alias), "%s", label ? label : ""); }

void dev_note_banner_set(const char* text) {
    DevFrame* f = cur_frame();
    const u32 off = add_str(&f->text, text ? text : "");
    if (off != ~0u) vec_push(&f->banners, off);
}

void dev_note_dialog_set(const char* title) {
    DevFrame* f = cur_frame();
    const char* hh = title ? strstr(title, "##") : nullptr;
    const u32 off = title ? add_text(&f->text, title, hh ? (u32)(hh - title) : (u32)strlen(title)) : ~0u;
    if (off != ~0u) vec_push(&f->dialogs, off);
}

void dev_note_error_set(const char* title, const char* message) {
    char line[4400];
    snprintf(line, sizeof(line), "%s: %s", title && title[0] ? title : "Error", message ? message : "");
    if (s_errors.count < 256) {
        const u32 off = add_str(&s_errors_text, line);
        if (off != ~0u) vec_push(&s_errors, off);
    }
    dev_script_log("[script] error dialog: %s", line);
}

// Called by ImGui for every item with an id (IMGUI_ENABLE_TEST_ENGINE, only while g.TestEngineHookItems is set).
void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* item_data) {
    if (!g_dev_script_on || !item_data) {   // null item data: a window registering itself
        return;
    }
    DevFrame* f = cur_frame();
    if (f->items.count >= 100000) return;
    DevItem it = { id, ~0u, (u16)ctx->BeginPopupStack.Size, (item_data->ItemFlags & ImGuiItemFlags_Disabled) != 0, false,
                   bb.GetCenter() };
    if (s_alias[0]) {
        it.label = add_str(&f->text, s_alias);
        it.aliased = true;
        s_alias[0] = 0;
    }
    vec_push(&f->items, it);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (!g_dev_script_on || !label) return;
    DevFrame* f = cur_frame();
    for (u32 k = 0; k < 8 && k < f->items.count; ++k) {
        DevItem* it = &f->items.data[f->items.count - 1 - k];
        if (it->id != id) continue;
        // The outermost widget reports last (MenuItem after its inner Selectable("")): its label wins.
        if (!it->aliased && label[0]) it->label = add_str(&f->text, label);
        else if (it->label == ~0u) it->label = add_str(&f->text, label);
        return;
    }
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

u32 dev_banner_count() { return last_frame()->banners.count; }
const char* dev_banner(u32 i) { return last_frame()->text.data + last_frame()->banners.data[i]; }
u32 dev_dialog_count() { return last_frame()->dialogs.count; }
const char* dev_dialog(u32 i) { return last_frame()->text.data + last_frame()->dialogs.data[i]; }
u32 dev_error_count() { return s_errors.count; }
const char* dev_error(u32 i) { return s_errors_text.data + s_errors.data[i]; }
u32 dev_step_index() { return s_s.cur; }
u32 dev_item_count() { return last_frame()->items.count; }
const char* dev_item_label_at(u32 i) {
    const DevFrame* f = last_frame();
    return f->items.data[i].label == ~0u ? nullptr : f->text.data + f->items.data[i].label;
}

// ---- click by label --------------------------------------------------------------------------------------------------

// Display part of an ImGui label (before "##"), trailing spaces dropped.
static u32 display_len(const char* label) {
    const char* hh = strstr(label, "##");
    u32 n = hh ? (u32)(hh - label) : (u32)strlen(label);
    while (n && label[n - 1] == ' ') --n;
    return n;
}

static bool label_matches(const char* label, const char* want) {
    if (want[0] == '#' && want[1] == '#') {
        const char* hh = strstr(label, "##");
        return !strcmp(label, want) || (hh && !strcmp(hh, want));
    }
    u32 wl = (u32)strlen(want);
    while (wl && want[wl - 1] == ' ') --wl;
    const u32 dl = display_len(label);
    if (wl && want[wl - 1] == '*') return wl - 1 <= dl && !memcmp(label, want, wl - 1);
    return wl == dl && !memcmp(label, want, wl);
}

// The item to activate: inside the topmost popups first; while a modal is open never one behind it.
static i32 find_item(const char* want, bool* only_disabled) {
    const DevFrame* f = last_frame();
    const bool modal = ImGui::GetTopMostPopupModal() != nullptr;
    i32 best = -1;
    *only_disabled = false;
    for (u32 i = 0; i < f->items.count; ++i) {
        const DevItem& it = f->items.data[i];
        if (it.label == ~0u || (modal && it.depth == 0) || !label_matches(f->text.data + it.label, want)) continue;
        if (it.disabled) {
            *only_disabled = best < 0;
            continue;
        }
        if (best < 0 || it.depth > f->items.data[best].depth) best = (i32)i;
    }
    if (best >= 0) *only_disabled = false;
    return best;
}

// ---- input ----------------------------------------------------------------------------------------------------------------

static void chord_event(int chord, bool down) {
    ImGuiIO& io = ImGui::GetIO();
    if (chord & ImGuiMod_Ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, down);
    if (chord & ImGuiMod_Shift) io.AddKeyEvent(ImGuiMod_Shift, down);
    if (chord & ImGuiMod_Alt) io.AddKeyEvent(ImGuiMod_Alt, down);
    io.AddKeyEvent((ImGuiKey)(chord & ~ImGuiMod_Mask_), down);
}

static const char* clip_get(ImGuiContext*) { return s_clipboard.data ? s_clipboard.data : ""; }
static void clip_set(ImGuiContext*, const char* text) {
    s_clipboard.count = 0;
    add_str(&s_clipboard, text ? text : "");
}

// ---- loading ----------------------------------------------------------------------------------------------------------------

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool dev_script_load(const char* text, u32 timeout_ms, char* err, u32 cap) {
    s_s = {};
    for (const char* p = text; *p;) {
        const char* e = p;
        while (*e && *e != ';' && *e != '\n' && *e != '\r') ++e;
        const char* a = p;
        const char* b = e;
        while (a < b && (*a == ' ' || *a == '\t')) ++a;
        while (b > a && (b[-1] == ' ' || b[-1] == '\t')) --b;
        if (a < b && *a != '#') {
            const u32 off = s_s.text.count;
            for (const char* q = a; q < b; ++q) {
                char c = *q;
                if (c == '%' && q + 2 < b && hex_digit(q[1]) >= 0 && hex_digit(q[2]) >= 0) {
                    c = (char)(hex_digit(q[1]) * 16 + hex_digit(q[2]));
                    q += 2;
                }
                vec_push(&s_s.text, c);
            }
            vec_push(&s_s.text, '\0');
            vec_push(&s_s.steps, off);
        }
        p = *e ? e + 1 : e;
    }
    if (!s_s.steps.count) {
        snprintf(err, cap, "the script has no steps");
        return false;
    }
    for (u32 i = 0; i < s_s.steps.count; ++i) {
        const char* st = s_s.text.data + s_s.steps.data[i];
        const char* colon = strchr(st, ':');
        static const char* const kinds[] = { "key", "type", "click", "hover", "act", "open", "view", "wait", "until", "expect", "state", "shot", "echo" };
        bool known = !strcmp(st, "exit");
        for (u32 k = 0; k < ARRAY_COUNT(kinds) && !known; ++k)
            known = colon && (u32)(colon - st) == strlen(kinds[k]) && !strncmp(st, kinds[k], colon - st);
        if (!known && !chord_parse(st)) {
            snprintf(err, cap, "step %u: unknown step \"%s\"", i + 1, st);
            return false;
        }
        if (colon && !strncmp(st, "key:", 4) && !chord_parse(colon + 1)) {
            snprintf(err, cap, "step %u: unknown key chord \"%s\"", i + 1, colon + 1);
            return false;
        }
    }
    s_s.loaded = true;
    s_s.deadline = (timeout_ms ? timeout_ms : 60000) / 1000.0;
    return true;
}

void dev_script_start() {
    if (!s_s.loaded) return;
    g_dev_script_on = true;
    GImGui->TestEngineHookItems = true;
    ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    pio.Platform_GetClipboardTextFn = clip_get;
    pio.Platform_SetClipboardTextFn = clip_set;
    s_s.deadline += timer_now();
    s_s.last_busy = timer_now();
    dev_script_log("[script] %u steps", s_s.steps.count);
}

bool dev_script_running() { return g_dev_script_on && s_s.cur < s_s.steps.count && !s_s.quit; }
bool dev_script_quit() { return s_s.quit; }
int dev_script_exit_code() { return s_s.exit_code; }

const wchar_t* dev_script_take_shot() {
    if (!s_s.shot_ready) return nullptr;
    s_s.shot_ready = false;
    return s_s.shot;
}

static void stop(int code, const char* why) {
    if (why) dev_script_log("[script] %s", why);
    if (code) {
        dev_state_log();        // what the UI looked like (stderr)
    }
    s_s.exit_code = code;
    s_s.quit = true;
}

// ---- steps --------------------------------------------------------------------------------------------------------------------

static bool busy_now() {
    const u8 st = repo_state();
    return ui_busy() || (app_repo_path() && (st == REPO_NONE || st == REPO_OPENING));
}

static u8 step_wait(const char* arg) {
    if (!strcmp(arg, "idle")) return s_s.idle_frames >= 3 && timer_now() - s_s.last_busy >= 0.4 ? DEV_DONE : DEV_PENDING;
    char* end = nullptr;
    const long ms = strtol(arg, &end, 10);
    if (!end || *end || ms < 0) return dev_fail("wait: expected \"idle\" or milliseconds, got \"%s\"", arg);
    return (timer_now() - s_s.step_time) * 1000.0 >= (f64)ms ? DEV_DONE : DEV_PENDING;
}

static u8 step_click(const char* want) {
    bool only_disabled = false;
    const i32 i = find_item(want, &only_disabled);
    if (i < 0) {
        ++s_s.click_misses;
        if (only_disabled) snprintf(s_fail, sizeof(s_fail), "\"%s\" is disabled", want);
        else snprintf(s_fail, sizeof(s_fail), "no item \"%s\" on screen", want);
        return DEV_PENDING;
    }
    ImGui::ActivateItemByID(last_frame()->items.data[i].id);
    s_s.settle = 2;         // activation happens in the next frame, its effect shows in the one after
    return DEV_DONE;
}

static u8 step_hover(const char* want) {
    bool only_disabled = false;
    i32 i = find_item(want, &only_disabled);
    if (i < 0 && only_disabled) {           // disabled items have tooltips too
        const DevFrame* f = last_frame();
        for (u32 k = 0; k < f->items.count && i < 0; ++k)
            if (f->items.data[k].label != ~0u && label_matches(f->text.data + f->items.data[k].label, want)) i = (i32)k;
    }
    if (i < 0) {
        snprintf(s_fail, sizeof(s_fail), "no item \"%s\" on screen", want);
        return DEV_PENDING;
    }
    ImGui::GetIO().AddMousePosEvent(last_frame()->items.data[i].center.x, last_frame()->items.data[i].center.y);
    s_s.settle = 2;
    return DEV_DONE;
}

static u8 step_act(const char* spec) {
    char name[128];
    const char* colon = strchr(spec, ':');
    const u32 nl = colon ? (u32)(colon - spec) : (u32)strlen(spec);
    snprintf(name, sizeof(name), "%.*s", (int)nl, spec);
    for (u32 i = 0; i < s_action_count; ++i)
        if (!strcmp(s_actions[i].name, name)) {
            const u8 r = s_actions[i].fn(colon ? colon + 1 : "");
            if (r == DEV_DONE) s_s.settle = 1;
            return r;
        }
    return dev_fail("unknown action \"%s\"", name);
}

static u8 step_open(const char* name) {
    if (s_s.step_frame == s_s.frame) {
        views_dev_open(name);
        return DEV_PENDING;
    }
    if (views_dev_open_pending()) return DEV_PENDING;
    s_s.settle = 2;
    return DEV_DONE;
}

static u8 step_view(const char* steps) {
    if (s_s.step_frame == s_s.frame) {
        history_dev_view(steps);
        return DEV_PENDING;
    }
    if (history_dev_pending()) return DEV_PENDING;
    s_s.settle = 2;
    return DEV_DONE;
}

static u8 step_shot(const char* path) {
    if (s_s.frame - s_s.step_frame < 3) return DEV_PENDING;     // let a couple of frames settle (DWM composition)
    if (!wide_from_utf8(s_s.shot, ARRAY_COUNT(s_s.shot), path)) return dev_fail("bad shot path");
    s_s.shot_ready = true;
    s_s.settle = 1;
    return DEV_DONE;
}

static u8 run_step(const char* st) {
    s_fail[0] = 0;
    const char* colon = strchr(st, ':');
    const char* arg = colon ? colon + 1 : "";
    auto is = [&](const char* kind) { const size_t n = strlen(kind); return colon && (size_t)(colon - st) == n && !strncmp(st, kind, n); };
    if (!strcmp(st, "exit")) {
        stop(0, "exit");
        return DEV_DONE;
    }
    if (is("wait")) return step_wait(arg);
    if (is("click")) return step_click(arg);
    if (is("hover")) return step_hover(arg);
    if (is("act")) return step_act(arg);
    if (is("open")) return step_open(arg);
    if (is("view")) return step_view(arg);
    if (is("shot")) return step_shot(arg);
    if (is("echo")) {
        dev_script_log("[script] %s", arg);
        return DEV_DONE;
    }
    if (is("type")) {
        ImGui::GetIO().AddInputCharactersUTF8(arg);
        s_s.settle = 1;
        return DEV_DONE;
    }
    if (is("state")) {
        char err[256];
        return dev_state_write(arg, err, sizeof(err)) ? DEV_DONE : dev_fail("state: %s", err);
    }
    if (is("until") || is("expect")) {
        char msg[1024];
        const u8 r = dev_state_check(arg, msg, sizeof(msg));
        if (r == DEV_STATE_TRUE) return DEV_DONE;
        if (r == DEV_STATE_BAD) return dev_fail("%s", msg);
        if (is("until")) {
            snprintf(s_fail, sizeof(s_fail), "%s", msg);
            return DEV_PENDING;
        }
        return dev_fail("expectation failed: %s", msg);
    }
    const int chord = chord_parse(is("key") ? arg : st);
    if (!chord) return dev_fail("unknown key \"%s\"", st);
    chord_event(chord, true);
    s_s.held_chord = chord;
    return DEV_DONE;
}

void dev_script_before_frame() {
    if (!g_dev_script_on) return;
    // The frame just drawn becomes "last"; the next one records into the other buffer.
    s_cur = 1 - s_cur;
    frame_clear(cur_frame());
    s_alias[0] = 0;
    ++s_s.frame;
    const f64 now = timer_now();
    if (busy_now()) {
        s_s.idle_frames = 0;
        s_s.last_busy = now;
    } else {
        ++s_s.idle_frames;
    }
    if (s_s.quit) return;
    if (s_s.held_chord) {
        chord_event(s_s.held_chord, false);
        s_s.held_chord = 0;
        s_s.settle = 1;
        return;
    }
    if (s_s.settle) {
        --s_s.settle;
        return;
    }
    if (s_s.cur >= s_s.steps.count) {
        dev_script_log("[script] done");
        g_dev_script_on = false;        // the window takes real input from here on
        GImGui->TestEngineHookItems = false;
        return;
    }
    if (now > s_s.deadline) {
        char why[2600];
        snprintf(why, sizeof(why), "timeout in step %u \"%s\"%s%s", s_s.cur + 1, s_s.text.data + s_s.steps.data[s_s.cur], s_fail[0] ? ": " : "",
                 s_fail);
        stop(3, why);
        return;
    }
    // Instant steps (state, expect, echo) run on in the same frame; anything with an effect on the UI ends it.
    for (u32 guard = 0; guard < 64 && s_s.cur < s_s.steps.count && !s_s.quit; ++guard) {
        const char* st = s_s.text.data + s_s.steps.data[s_s.cur];
        if (!s_s.step_started) {
            s_s.step_started = true;
            s_s.step_frame = s_s.frame;
            s_s.step_time = now;
            s_s.click_misses = 0;
            dev_script_log("[script] %u/%u %s", s_s.cur + 1, s_s.steps.count, st);
        }
        const u8 r = run_step(st);
        if (r == DEV_PENDING) return;
        if (r == DEV_FAIL) {
            char why[2600];
            snprintf(why, sizeof(why), "step %u \"%s\" failed: %s", s_s.cur + 1, st, s_fail[0] ? s_fail : "?");
            stop(2, why);
            return;
        }
        ++s_s.cur;
        s_s.step_started = false;
        if (s_s.settle || s_s.held_chord || s_s.shot_ready) return;
        if (!strncmp(st, "state:", 6) || !strncmp(st, "expect:", 7) || !strncmp(st, "until:", 6) || !strncmp(st, "echo:", 5)) continue;
        return;
    }
}
