// GUI entry: Win32 window + D3D11 swapchain + Dear ImGui loop, idle when there is no input.
// Shell modeled on peregrine-decomp / ez-pc-bench src/app/main_gui.cpp (theme, title bar colors, DPI, frame pacing);
// the window contents are behind app/ui.h.
//
// Dev flags (never saved): --ini <file> (settings file), --no-ini (none), --theme system|dark|light,
// --shot <file.png> (PNG of the window after the first frames settle), --exit (quit after --shot), --repo <path>
// (add + select a repository for this run), --demo (sample data, no ini unless --ini), --demo-dialog <name>,
// --split (split diffs for this run), --shot-after <ms> (the shot no earlier than this), --view <steps> (History tab
// dev hooks: "history,row:3,menu", "compare:main,compare-ahead", ... see view_history.cpp), --script "<steps>" /
// --script-file <path> + --script-timeout <ms> (scripted input for end-to-end tests, app/dev_script.h; the exit code
// is the script's), --size <w>x<h> (window size in 100 % pixels instead of the saved / default 1200 x 750; the
// minimum 760 x 480 still applies).
#include "app/avatar.h"
#include "app/dev_script.h"
#include "app/image_view.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/theme.h"
#include "app/ui.h"
#include "app/update.h"
#include "zc/capture.h"
#include "zc/dialogs.h"
#include "zc/file.h"
#include "zc/gfx.h"
#include "zc/placement.h"
#include "zc/timer.h"
#include "zc/vec.h"
#include "zc/win_style.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static Gfx s_gfx;
static HWND s_hwnd;
static f32 s_dpi_scale = 1.0f;
static bool s_dpi_changed;
static bool s_activated;            // WM_ACTIVATEAPP (true) since the last frame

void* gui_d3d_device() { return s_gfx.device; }     // image_view.h (image diff textures)

// ---- window ----------------------------------------------------------------------------------------

// Title bar matching the app background and mode (Windows 11; silently ignored elsewhere).
static void style_window(HWND hwnd) {
    f32 bg[3], fg[3];
    theme_bg_rgb(bg);
    theme_text_rgb(fg);
    style_title_bar(hwnd, theme_is_dark(), bg, fg);
}

static void set_title() {
    wchar_t title[1200];
    if (const char* name = ui_title()) {
        wchar_t w[1024];
        wide_from_utf8(w, 1024, name);
        swprintf(title, 1200, L"%s - Sandcat", w);
    } else {
        wcscpy_s(title, L"Sandcat");
    }
    SetWindowTextW(s_hwnd, title);
}

static void save_window_placement() {
    WinPlacement p;
    if (!save_placement(s_hwnd, &p)) return;
    g_settings.has_placement = true;
    g_settings.x = p.x;
    g_settings.y = p.y;
    g_settings.w = p.w;
    g_settings.h = p.h;
    g_settings.maximized = p.maximized;
}

// Folder picker / open-file dialog (common item dialog; COM is initialized in wWinMain). Runs outside the ImGui frame.
static void run_os_dialog(const UiOsDialog* d) {
    const PickFilter filter = { d->filter_name, d->filter_spec };
    PickOptions o;
    o.kind = d->folder ? PICK_FOLDER : PICK_FILE;
    o.title = d->title;
    o.initial_dir = d->initial;
    if (!d->folder && d->filter_spec[0]) {
        o.filters = &filter;
        o.filter_count = 1;
    }
    o.owner = s_hwnd;
    static char path[PATH_CAP];
    ui_os_dialog_done(pick_run(&o, path, sizeof(path)) ? path : nullptr);
}

static bool s_scripted;     // --shot / --script runs: no ini, don't take the focus, draw every frame
static bool s_shot_run;     // --shot
// Real input is ignored during a --shot run and while a --script has steps left.
static bool input_blocked() { return s_shot_run || dev_script_running(); }

static LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (input_blocked() && is_user_input(msg)) return DefWindowProcW(hwnd, msg, wp, lp);
    if (const i32 zoom = win_ctrl_wheel_steps(msg, wp)) {
        ui_zoom(zoom);
        return 0;
    }
    // Held keys cleared right away: modal OS dialogs queue focus changes before the next NewFrame.
    if (msg == WM_KILLFOCUS) win_clear_imgui_input();
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
        case WM_SIZE:
            gfx_on_size(&s_gfx, wp, lp);
            return 0;
        case WM_DPICHANGED:
            s_dpi_scale = win_dpi_changed(hwnd, wp, lp, s_dpi_scale);
            s_dpi_changed = true;
            return 0;
        case WM_ACTIVATEAPP:
            if (wp) s_activated = true;
            break;
        case WM_GETMINMAXINFO:          // below this the three panes no longer fit
            win_min_track_size(lp, 760, 480, s_dpi_scale);
            return 0;
        case WM_SETTINGCHANGE:
            if (win_is_theme_change(msg, lp)) theme_system_changed();
            break;
        case WM_DROPFILES:
            win_drop_files(wp, [](void*, const char* const* paths, u32 count) { ui_files_dropped(paths, count); }, nullptr, 32);
            return 0;
        case WM_SYSCOMMAND:
            if (win_suppress_keymenu(wp, lp, false)) return 0;
            break;
        case WM_CLOSE:
            save_window_placement();
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// --script / --script-file: steps appended (UTF-8), several flags run one after the other.
static bool script_append(Vec<char>* s, const char* text, u32 len) {
    if (s->count) vec_push(s, '\n');
    if (!vec_reserve(s, s->count + len + 1)) return false;
    memcpy(s->data + s->count, text, len);
    s->count += len;
    return true;
}

static bool script_append_arg(Vec<char>* s, const wchar_t* arg) {
    static char buf[32768];
    const u32 n = utf8_from_wide(buf, sizeof(buf), arg);
    return (n || !arg[0]) && script_append(s, buf, n);
}

static bool script_append_file(Vec<char>* s, const wchar_t* path) {
    MappedFile f = {};
    if (!file_map(&f, path)) return false;
    const bool ok = f.size < 16 * MiB && script_append(s, (const char*)f.data, (u32)f.size);
    file_unmap(&f);
    return ok;
}

static i32 s_size_w, s_size_h;     // --size <w>x<h> (logical px, dev): this window size, no saved placement

// The saved placement, if it is still on a monitor; else the default (or --size) size on the primary work area.
static bool start_rect(WinRect* r, bool* maximized) {
    WinPlacement saved = {};
    saved.valid = g_settings.has_placement && !s_size_w;
    saved.x = g_settings.x;
    saved.y = g_settings.y;
    saved.w = g_settings.w;
    saved.h = g_settings.h;
    saved.maximized = g_settings.maximized;
    PlacementOptions o;
    o.default_w = s_size_w ? s_size_w : 1200;
    o.default_h = s_size_h ? s_size_h : 750;
    o.min_saved_w = o.min_saved_h = 0;
    return initial_rect(&saved, &o, s_dpi_scale, r, maximized);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // DLLs loaded at run time (also by shell extensions in the file dialogs / Explorer calls): never from the current
    // directory (a repository started from a terminal) or PATH (cmake/hardening.cmake covers static imports).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    SetDllDirectoryW(L"");
    ImGui_ImplWin32_EnableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    char theme_arg[64] = {}, repo_arg[1024] = {};
    wchar_t ini_arg[1024] = {}, shot_arg[1024] = {};
    bool no_ini = false, exit_after_shot = false;
    UiDevFlags dev = {};
    f64 shot_after = 0.0;           // --shot-after <ms>: not before this long after start (watcher / timing checks)
    Vec<char> script = {};          // --script "<steps>" / --script-file <path> (UTF-8)
    u32 script_timeout = 60000;
    bool script_bad = false;
    if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            if (!wcscmp(argv[i], L"--ini") && i + 1 < argc) wcsncpy_s(ini_arg, argv[++i], _TRUNCATE);
            else if (!wcscmp(argv[i], L"--no-ini")) no_ini = true;
            else if (!wcscmp(argv[i], L"--theme") && i + 1 < argc) utf8_from_wide(theme_arg, sizeof(theme_arg), argv[++i]);
            else if (!wcscmp(argv[i], L"--shot") && i + 1 < argc) wcsncpy_s(shot_arg, argv[++i], _TRUNCATE);
            else if (!wcscmp(argv[i], L"--exit")) exit_after_shot = true;
            else if (!wcscmp(argv[i], L"--repo") && i + 1 < argc) utf8_from_wide(repo_arg, sizeof(repo_arg), argv[++i]);
            else if (!wcscmp(argv[i], L"--demo")) dev.demo = true;
            else if (!wcscmp(argv[i], L"--demo-dialog") && i + 1 < argc) {
                dev.demo = true;
                utf8_from_wide(dev.demo_dialog, sizeof(dev.demo_dialog), argv[++i]);
            } else if (!wcscmp(argv[i], L"--split")) dev.split = true;
            else if (!wcscmp(argv[i], L"--open") && i + 1 < argc) utf8_from_wide(dev.open, sizeof(dev.open), argv[++i]);
            else if (!wcscmp(argv[i], L"--shot-after") && i + 1 < argc) shot_after = _wtoi(argv[++i]) / 1000.0;
            else if (!wcscmp(argv[i], L"--view") && i + 1 < argc) utf8_from_wide(dev.view, sizeof(dev.view), argv[++i]);
            else if (!wcscmp(argv[i], L"--script") && i + 1 < argc) script_bad |= !script_append_arg(&script, argv[++i]);
            else if (!wcscmp(argv[i], L"--script-file") && i + 1 < argc) script_bad |= !script_append_file(&script, argv[++i]);
            else if (!wcscmp(argv[i], L"--script-timeout") && i + 1 < argc) script_timeout = (u32)_wtoi(argv[++i]);
            else if (!wcscmp(argv[i], L"--size") && i + 1 < argc) {
                const wchar_t* v = argv[++i];
                const wchar_t* x = wcschr(v, L'x');
                s_size_w = _wtoi(v);
                s_size_h = x ? _wtoi(x + 1) : 0;
                if (s_size_w < 200 || s_size_h < 200) s_size_w = s_size_h = 0;
            }
        }
        LocalFree(argv);
    }
    const bool have_script = script.count || script_bad;
    if (have_script) {
        char err[512] = "cannot read the script";
        vec_push(&script, '\0');
        if (script_bad || !dev_script_load(script.data, script_timeout, err, sizeof(err))) {
            dev_script_log("[script] %s", err);
            vec_free(&script);
            return 2;
        }
        vec_free(&script);
    }
    s_shot_run = shot_arg[0] != 0;
    s_scripted = s_shot_run || have_script;
    dev.scripted = s_scripted;
    if (s_scripted) quiet_errors(QUIET_ABORT);      // a failed assert in a test run: stderr + exit, no message box

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    settings_init(ini_arg[0] ? ini_arg : nullptr, no_ini || ((s_scripted || dev.demo) && !ini_arg[0]));
    if (!s_scripted && update_init()) {
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::DestroyContext();
        CoUninitialize();
        return 0;
    }
    ui_dev_flags(&dev);
    if (repo_arg[0]) {
        const i32 idx = settings_add_repo(repo_arg);
        if (idx >= 0) g_settings.selected_repo = idx;
    }
    const ThemeMode saved_theme = theme_find(g_settings.theme);     // unknown ids (old named themes): system
    strncpy_s(g_settings.theme, theme_id(saved_theme), _TRUNCATE);
    theme_set_mode(theme_arg[0] ? theme_find(theme_arg) : saved_theme);
    theme_take_change();

    s_dpi_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));
    f32 bg[3];
    theme_bg_rgb(bg);
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, wnd_proc, 0, 0, inst, nullptr, LoadCursorW(nullptr, IDC_ARROW),
                       CreateSolidBrush(to_colorref(bg)), nullptr, L"lw-gh-gui", nullptr };
    wc.hIcon = (HICON)load_app_icon(inst, MAKEINTRESOURCEW(1), SM_CXICON);
    wc.hIconSm = (HICON)load_app_icon(inst, MAKEINTRESOURCEW(1), SM_CXSMICON);
    RegisterClassExW(&wc);
    WinRect rect;
    bool maximized;
    const bool use_placement = start_rect(&rect, &maximized);
    // Scripted runs: WS_EX_NOACTIVATE, or Windows hands them the activation when the foreground window closes (seen with
    // eight end-to-end tests at once); scripts inject input into ImGui and never need the focus.
    const DWORD ex_style = s_scripted ? WS_EX_NOACTIVATE : 0;
    s_hwnd = CreateWindowExW(ex_style, wc.lpszClassName, L"Sandcat", WS_OVERLAPPEDWINDOW, rect.left, rect.top,
                             rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, inst, nullptr);
    style_window(s_hwnd);
    DragAcceptFiles(s_hwnd, TRUE);
    if (!create_device(&s_gfx, s_hwnd, 0)) {
        MessageBoxW(nullptr, L"Failed to create a Direct3D 11 device.", L"Sandcat", MB_ICONERROR);
        update_shutdown();
        return 1;
    }
    // Scripted runs (tests, screenshots) show up behind every other window, never activated: they don't cover what the
    // user works on, and PrintWindow still captures them.
    placement_show(s_hwnd, use_placement ? &rect : nullptr, maximized, s_scripted ? PLACEMENT_SHOW_BOTTOM : PLACEMENT_SHOW_NORMAL);

    s_dpi_scale = ImGui_ImplWin32_GetDpiScaleForHwnd(s_hwnd);
    s_dpi_changed = false;
    theme_apply_style(s_dpi_scale);
    ImGui_ImplWin32_Init(s_hwnd);
    ImGui_ImplDX11_Init(s_gfx.device, s_gfx.ctx);
    theme_load_fonts();
    ImGui::GetIO().FontDefault = g_fonts.regular;
    ui_init(s_hwnd);
    if (settings_ignored_why()[0]) {
        char msg[512];
        if (settings_path()[0])
            snprintf(msg, sizeof(msg), "lw-gh-gui.ini next to the program was not used: %s. Settings are read from and "
                     "saved to %s instead.", settings_ignored_why(), settings_path());
        else
            snprintf(msg, sizeof(msg), "lw-gh-gui.ini next to the program was not used: %s. Settings are not saved.",
                     settings_ignored_why());
        ui_error_show("Settings file ignored", msg, nullptr);
    }
    dev_script_start();
    set_title();

    // Frame pacing: vsync while there is input (and for a second after it), otherwise sleep until a message.
    f64 last_input = timer_now();
    const f64 start_time = timer_now();
    u32 frame = 0, shot_idle = 0;
    bool quit = false;
    while (!quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) quit = true;
            last_input = timer_now();
        }
        if (quit) break;
        if (s_activated) {
            s_activated = false;
            ui_app_activated();
        }
        if (ui_poll()) {
            last_input = timer_now();
            set_title();
        }
        const bool occluded = gfx_occluded(&s_gfx);
        const bool busy = ui_busy();
        const bool every_frame = s_shot_run || dev_script_running();
        if (!every_frame && (occluded || (timer_now() - last_input > 1.0 && !busy))) {
            MsgWaitForMultipleObjectsEx(0, nullptr, occluded ? 100 : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            continue;
        }
        if (!every_frame && busy && timer_now() - last_input > 1.0)
            MsgWaitForMultipleObjectsEx(0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        s_gfx.occluded = false;
        if (s_dpi_changed || theme_take_change()) {
            theme_apply_style(s_dpi_scale);
            style_window(s_hwnd);
            s_dpi_changed = false;
        }
        gfx_apply_resize(&s_gfx);

        dev_script_before_frame();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui_draw(&quit);
        ImGui::Render();
        f32 clear[4] = { 0, 0, 0, 1 };
        theme_bg_rgb(clear);
        gfx_clear(&s_gfx, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        gfx_present(&s_gfx);
        ++frame;
        if (const wchar_t* shot = ui_take_shot()) capture_window_png(s_hwnd, shot);
        if (const wchar_t* shot = dev_script_take_shot()) capture_window_png(s_hwnd, shot);
        if (dev_script_quit()) quit = true;
        // Modal OS dialogs run outside the ImGui frame (they pump messages into wnd_proc); never in scripted runs.
        UiOsDialog os_dialog;
        if (!input_blocked() && ui_take_os_dialog(&os_dialog)) {
            run_os_dialog(&os_dialog);
            last_input = timer_now();
        }
        // --shot: once background work is idle and a few frames have settled (fonts, layout), capture and maybe exit.
        // Idle frames in a row (the frame itself may start work, and DWM composes a presented frame a little later).
        shot_idle = !busy && !ui_busy() ? shot_idle + 1 : 0;
        if (shot_arg[0] && frame > 8 && shot_idle >= 4 && timer_now() - start_time >= shot_after) {
            capture_window_png(s_hwnd, shot_arg);
            shot_arg[0] = 0;
            if (exit_after_shot) quit = true;
        }
    }

    if (IsWindow(s_hwnd)) {
        save_window_placement();
        ShowWindow(s_hwnd, SW_HIDE);
    }
    settings_save();
    ui_shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    image_diff_free();
    avatar_free();
    destroy_device(&s_gfx);
    DestroyWindow(s_hwnd);
    UnregisterClassW(wc.lpszClassName, inst);
    CoUninitialize();
    update_shutdown();
    return dev_script_exit_code();
}
