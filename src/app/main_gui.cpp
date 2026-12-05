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
#include "app/dev_script.h"
#include "app/image_view.h"
#include "app/settings.h"
#include "app/theme.h"
#include "app/ui.h"
#include "core/file.h"
#include "core/timer.h"
#include "core/vec.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#pragma comment(lib, "windowscodecs")   // dev screenshots (PNG)

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {
struct Gfx {
    ID3D11Device* device;
    ID3D11DeviceContext* ctx;
    IDXGISwapChain* swapchain;
    ID3D11RenderTargetView* rtv;
    UINT resize_w, resize_h;
    bool occluded;
};
}  // namespace
static Gfx s_gfx;
static HWND s_hwnd;
static f32 s_dpi_scale = 1.0f;
static bool s_dpi_changed;
static bool s_activated;            // WM_ACTIVATEAPP (true) since the last frame

// ---- D3D11 -----------------------------------------------------------------------------------------

static void create_rtv() {
    ID3D11Texture2D* back = nullptr;
    s_gfx.swapchain->GetBuffer(0, IID_PPV_ARGS(&back));
    s_gfx.device->CreateRenderTargetView(back, nullptr, &s_gfx.rtv);
    back->Release();
}

static void release_rtv() {
    if (s_gfx.rtv) { s_gfx.rtv->Release(); s_gfx.rtv = nullptr; }
}

static bool create_device(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1, D3D11_SDK_VERSION,
                                               &sd, &s_gfx.swapchain, &s_gfx.device, nullptr, &s_gfx.ctx);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &sd,
                                           &s_gfx.swapchain, &s_gfx.device, nullptr, &s_gfx.ctx);
    if (FAILED(hr)) return false;
    create_rtv();
    return true;
}

void* gui_d3d_device() { return s_gfx.device; }     // image_view.h (image diff textures)

static void destroy_device() {
    image_diff_free();
    release_rtv();
    if (s_gfx.swapchain) s_gfx.swapchain->Release();
    if (s_gfx.ctx) s_gfx.ctx->Release();
    if (s_gfx.device) s_gfx.device->Release();
    s_gfx = {};
}

// ---- window ----------------------------------------------------------------------------------------

static COLORREF to_colorref(const f32 c[3]) {
    return RGB((int)(c[0] * 255 + 0.5f), (int)(c[1] * 255 + 0.5f), (int)(c[2] * 255 + 0.5f));
}

// Title bar matching the app background and mode (Windows 11; silently ignored elsewhere).
static void style_title_bar(HWND hwnd) {
    const BOOL dark = theme_is_dark();
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    f32 bg[3], fg[3];
    theme_bg_rgb(bg);
    theme_text_rgb(fg);
    const COLORREF caption = to_colorref(bg), text = to_colorref(fg);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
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

static void save_placement() {
    WINDOWPLACEMENT wp = { sizeof(wp) };
    if (!GetWindowPlacement(s_hwnd, &wp)) return;
    const RECT& r = wp.rcNormalPosition;
    g_settings.has_placement = true;
    g_settings.x = r.left;
    g_settings.y = r.top;
    g_settings.w = r.right - r.left;
    g_settings.h = r.bottom - r.top;
    g_settings.maximized = wp.showCmd == SW_SHOWMAXIMIZED || IsZoomed(s_hwnd);
}

// Dev: PNG of the app window only (PrintWindow, never the screen).
static bool capture_window_png(HWND hwnd, const wchar_t* path) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;
    HDC wdc = GetDC(hwnd);
    HDC mdc = CreateCompatibleDC(wdc);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mdc, bmp);
    const BOOL ok = PrintWindow(hwnd, mdc, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
    SelectObject(mdc, old);
    bool saved = false;
    if (ok && bits) {
        IWICImagingFactory* f = nullptr;
        IWICStream* st = nullptr;
        IWICBitmapEncoder* enc = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
            SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path, GENERIC_WRITE)) &&
            SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
            SUCCEEDED(frame->SetSize((UINT)w, (UINT)h))) {
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&fmt);
            // PrintWindow leaves alpha undefined: force opaque.
            u8* px = (u8*)bits;
            for (int i = 0; i < w * h; ++i) px[i * 4 + 3] = 255;
            saved = SUCCEEDED(frame->WritePixels((UINT)h, (UINT)w * 4, (UINT)(w * h * 4), px)) && SUCCEEDED(frame->Commit()) &&
                    SUCCEEDED(enc->Commit());
        }
        if (frame) frame->Release();
        if (enc) enc->Release();
        if (st) st->Release();
        if (f) f->Release();
    }
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(hwnd, wdc);
    return saved;
}

// Folder picker / open-file dialog (common item dialog; COM is initialized in wWinMain). Runs outside the ImGui frame.
static void run_os_dialog(const UiOsDialog* d) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        ui_os_dialog_done(nullptr);
        return;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | (d->folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    if (d->title[0]) dlg->SetTitle(d->title);
    if (!d->folder && d->filter_spec[0]) {
        const COMDLG_FILTERSPEC spec[] = { { d->filter_name, d->filter_spec }, { L"All files", L"*.*" } };
        dlg->SetFileTypes(2, spec);
    }
    if (d->initial[0]) {
        wchar_t dir[1024];
        wcsncpy_s(dir, d->initial, _TRUNCATE);
        for (wchar_t* p = dir; *p; ++p)
            if (*p == L'/') *p = L'\\';
        const DWORD attr = GetFileAttributesW(dir);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            if (wchar_t* slash = wcsrchr(dir, L'\\')) *slash = 0;
        }
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(dir, nullptr, IID_PPV_ARGS(&folder)))) {
            dlg->SetFolder(folder);
            folder->Release();
        }
    }
    wchar_t path[1024] = {};
    bool ok = false;
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->Show(s_hwnd)) && SUCCEEDED(dlg->GetResult(&item))) {
        PWSTR p = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            ok = wcslen(p) < ARRAY_COUNT(path);
            if (ok) wcscpy_s(path, p);
            CoTaskMemFree(p);
        }
        item->Release();
    }
    dlg->Release();
    ui_os_dialog_done(ok ? path : nullptr);
}

static bool is_user_input(UINT msg) {
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_MOUSELEAVE ||
           msg == WM_NCMOUSEMOVE || msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_INPUTLANGCHANGE;
}

static bool s_scripted;     // --shot / --script runs: no ini, don't take the focus, draw every frame
static bool s_shot_run;     // --shot
// Real input is ignored during a --shot run and while a --script has steps left.
static bool input_blocked() { return s_shot_run || dev_script_running(); }

static LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (input_blocked() && is_user_input(msg)) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL)) {
        ui_zoom(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        return 0;
    }
    if (msg == WM_KILLFOCUS && ImGui::GetCurrentContext()) {
        // Clear held keys right away: modal OS dialogs queue focus changes before the next NewFrame and would leave
        // modifiers stuck down.
        ImGuiIO& io = ImGui::GetIO();
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
    }
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) { s_gfx.resize_w = LOWORD(lp); s_gfx.resize_h = HIWORD(lp); }
            return 0;
        case WM_DPICHANGED: {
            s_dpi_scale = HIWORD(wp) / 96.0f;
            s_dpi_changed = true;
            const RECT* r = (const RECT*)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_ACTIVATEAPP:
            if (wp) s_activated = true;
            break;
        case WM_GETMINMAXINFO: {        // below this the three panes no longer fit
            MINMAXINFO* mm = (MINMAXINFO*)lp;
            mm->ptMinTrackSize.x = (LONG)(760 * s_dpi_scale);
            mm->ptMinTrackSize.y = (LONG)(480 * s_dpi_scale);
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0) theme_system_changed();
            break;
        case WM_DROPFILES: {
            const HDROP drop = (HDROP)wp;
            const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            static wchar_t paths[32][1024];
            const wchar_t* list[32];
            u32 count = 0;
            for (UINT i = 0; i < n && count < ARRAY_COUNT(paths); ++i)
                if (DragQueryFileW(drop, i, paths[count], ARRAY_COUNT(paths[0]))) { list[count] = paths[count]; ++count; }
            DragFinish(drop);
            ui_files_dropped(list, count);
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_CLOSE:
            save_placement();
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

// The saved placement, if it is still on a monitor; else a default size on the primary work area.
static bool initial_rect(RECT* r, bool* maximized) {
    *maximized = false;
    if (g_settings.has_placement && !s_size_w) {
        const RECT s = { g_settings.x, g_settings.y, g_settings.x + g_settings.w, g_settings.y + g_settings.h };
        if (MonitorFromRect(&s, MONITOR_DEFAULTTONULL)) {
            *r = s;
            *maximized = g_settings.maximized;
            return true;
        }
    }
    RECT work = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = (int)((s_size_w ? s_size_w : 1200) * s_dpi_scale), h = (int)((s_size_h ? s_size_h : 750) * s_dpi_scale);
    if (w > (work.right - work.left) * 9 / 10) w = (work.right - work.left) * 9 / 10;
    if (h > (work.bottom - work.top) * 9 / 10) h = (work.bottom - work.top) * 9 / 10;
    r->left = work.left + (work.right - work.left - w) / 2;
    r->top = work.top + (work.bottom - work.top - h) / 2;
    r->right = r->left + w;
    r->bottom = r->top + h;
    return false;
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
    if (s_scripted) {       // a failed assert in a test run: a message on stderr + exit, no message box
        _set_error_mode(_OUT_TO_STDERR);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    settings_init(ini_arg[0] ? ini_arg : nullptr, no_ini || ((s_scripted || dev.demo) && !ini_arg[0]));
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
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);
    RECT rect;
    bool maximized;
    const bool use_placement = initial_rect(&rect, &maximized);
    // Scripted runs: WS_EX_NOACTIVATE, or Windows hands them the activation when the foreground window closes (seen with
    // eight end-to-end tests at once); scripts inject input into ImGui and never need the focus.
    const DWORD ex_style = s_scripted ? WS_EX_NOACTIVATE : 0;
    s_hwnd = CreateWindowExW(ex_style, wc.lpszClassName, L"Sandcat", WS_OVERLAPPEDWINDOW, rect.left, rect.top,
                             rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, inst, nullptr);
    style_title_bar(s_hwnd);
    DragAcceptFiles(s_hwnd, TRUE);
    if (!create_device(s_hwnd)) {
        MessageBoxW(nullptr, L"Failed to create a Direct3D 11 device.", L"Sandcat", MB_ICONERROR);
        return 1;
    }
    if (use_placement) {
        WINDOWPLACEMENT wp = { sizeof(wp) };
        GetWindowPlacement(s_hwnd, &wp);
        wp.rcNormalPosition = rect;
        wp.showCmd = s_scripted ? SW_HIDE : maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        SetWindowPlacement(s_hwnd, &wp);
    } else if (!s_scripted) {
        ShowWindow(s_hwnd, SW_SHOWDEFAULT);
    }
    // Scripted runs (tests, screenshots) show up behind every other window, never activated: they don't cover what the
    // user works on, and PrintWindow still captures them.
    if (s_scripted) SetWindowPos(s_hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (!s_scripted && !IsIconic(s_hwnd)) SetForegroundWindow(s_hwnd);
    UpdateWindow(s_hwnd);

    s_dpi_scale = ImGui_ImplWin32_GetDpiScaleForHwnd(s_hwnd);
    s_dpi_changed = false;
    theme_apply_style(s_dpi_scale);
    ImGui_ImplWin32_Init(s_hwnd);
    ImGui_ImplDX11_Init(s_gfx.device, s_gfx.ctx);
    theme_load_fonts();
    ImGui::GetIO().FontDefault = g_fonts.regular;
    ui_init(s_hwnd);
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
        const bool occluded = s_gfx.occluded && s_gfx.swapchain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED;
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
            style_title_bar(s_hwnd);
            s_dpi_changed = false;
        }
        if (s_gfx.resize_w && s_gfx.resize_h) {
            release_rtv();
            s_gfx.swapchain->ResizeBuffers(0, s_gfx.resize_w, s_gfx.resize_h, DXGI_FORMAT_UNKNOWN, 0);
            s_gfx.resize_w = s_gfx.resize_h = 0;
            create_rtv();
        }

        dev_script_before_frame();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui_draw(&quit);
        ImGui::Render();
        f32 clear[4] = { 0, 0, 0, 1 };
        theme_bg_rgb(clear);
        s_gfx.ctx->OMSetRenderTargets(1, &s_gfx.rtv, nullptr);
        s_gfx.ctx->ClearRenderTargetView(s_gfx.rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        s_gfx.occluded = s_gfx.swapchain->Present(1, 0) == DXGI_STATUS_OCCLUDED;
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
        save_placement();
        ShowWindow(s_hwnd, SW_HIDE);
    }
    settings_save();
    ui_shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_device();
    DestroyWindow(s_hwnd);
    UnregisterClassW(wc.lpszClassName, inst);
    CoUninitialize();
    return dev_script_exit_code();
}
