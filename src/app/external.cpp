#include "app/external.h"
#include "app/settings.h"
#include "core/file.h"
#include "core/pathsafe.h"
#include "core/proc.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

u32 ext_split_command(const char* cmdline, const char* path, bool append_path, char* buf, u32 buf_cap, const char** out,
                      u32 out_cap) {
    static wchar_t wline[4096];
    if (!cmdline || !cmdline[0] || !wide_from_utf8(wline, ARRAY_COUNT(wline), cmdline)) return 0;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(wline, &argc);
    if (!argv) return 0;
    u32 n = 0, used = 0;
    bool mentioned = false, overflow = false;
    auto put = [&](const char* s, u32 len) {
        if (used + len >= buf_cap) { overflow = true; return; }
        memcpy(buf + used, s, len);
        used += len;
    };
    for (int i = 0; i < argc && n + 1 < out_cap && !overflow; ++i) {
        char arg[2048];
        if (!utf8_from_wide(arg, sizeof(arg), argv[i]) && argv[i][0]) continue;
        out[n++] = buf + used;
        for (const char* p = arg; *p && !overflow;) {
            const char* hit = strstr(p, "{path}");
            if (!hit) { put(p, (u32)strlen(p)); break; }
            put(p, (u32)(hit - p));
            if (path) put(path, (u32)strlen(path));
            mentioned = true;
            p = hit + 6;
        }
        put("", 1);
    }
    LocalFree(argv);
    if (!overflow && append_path && !mentioned && path && n && n < out_cap) {
        out[n++] = buf + used;
        put(path, (u32)strlen(path) + 1);
    }
    return overflow ? 0 : n;
}

// Console programs (vim, a shell) get their own console; GUI programs need none.
static bool is_console_exe(const char* exe) {
    char full[MAX_PATH * 3];
    wchar_t w[MAX_PATH * 2];
    if (!proc_find_exe(exe, full, sizeof(full)) || !wide_from_utf8(w, ARRAY_COUNT(w), full)) return false;
    const DWORD_PTR r = SHGetFileInfoW(w, 0, nullptr, 0, SHGFI_EXETYPE);
    return LOWORD(r) == 0x4550 && HIWORD(r) == 0;      // "PE", no subsystem version = console
}

static bool spawn(const char* exe, const char* const* args, u32 n, const char* cwd, bool console, Err* err) {
    ProcOpts o = {};
    o.exe = exe;
    o.args = args;
    o.arg_count = n;
    o.cwd = cwd;
    o.new_console = console;
    char e[256];
    if (proc_spawn(&o, e, sizeof(e))) return true;
    err_set(err, "Could not start %s: %s", exe, e);
    return false;
}

static bool run_template(const char* cmdline, const char* path, bool append_path, const char* cwd, bool force_console, Err* err) {
    static char buf[8192];
    const char* argv[64];
    const u32 n = ext_split_command(cmdline, path, append_path, buf, sizeof(buf), argv, ARRAY_COUNT(argv));
    if (!n) {
        err_set(err, "The command line \"%s\" is empty or too long.", cmdline);
        return false;
    }
    // cmd, PowerShell, wt, bash, ... parse their command line again: a folder named "a;calc" or "a&calc" would run.
    const bool passes_path = append_path || strstr(cmdline, "{path}") != nullptr;
    if (passes_path && path && !path_ok_for_program(argv[0], path)) {
        err_set(err, "Not started: %s would read characters in \"%s\" (such as & ; %% ' $ or parentheses) as commands. "
                     "Rename it or choose another program in Options.", argv[0], path);
        return false;
    }
    return spawn(argv[0], argv + 1, n - 1, cwd, force_console || is_console_exe(argv[0]), err);
}

// VS Code: `code` on PATH is bin\code.cmd (not runnable without cmd.exe); its Code.exe sits one level up. Else the
// default per-user / machine install folders.
static bool find_vscode(char* out, u32 cap) {
    static wchar_t path[32768];
    if (GetEnvironmentVariableW(L"PATH", path, ARRAY_COUNT(path))) {
        for (wchar_t *ctx = nullptr, *dir = wcstok_s(path, L";", &ctx); dir; dir = wcstok_s(nullptr, L";", &ctx)) {
            if (!(dir[0] && dir[1] == L':')) continue;
            wchar_t cmd[MAX_PATH * 2], exe[MAX_PATH * 2];
            swprintf(cmd, ARRAY_COUNT(cmd), L"%s\\code.cmd", dir);
            swprintf(exe, ARRAY_COUNT(exe), L"%s\\..\\Code.exe", dir);
            if (GetFileAttributesW(cmd) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) {
                wchar_t full[MAX_PATH * 2];
                if (GetFullPathNameW(exe, ARRAY_COUNT(full), full, nullptr)) return utf8_from_wide(out, cap, full) > 0;
            }
        }
    }
    const KNOWNFOLDERID* roots[] = { &FOLDERID_UserProgramFiles, &FOLDERID_ProgramFiles };
    for (const KNOWNFOLDERID* id : roots) {
        PWSTR root = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &root))) {
            wchar_t exe[MAX_PATH * 2];
            swprintf(exe, ARRAY_COUNT(exe), L"%s\\Microsoft VS Code\\Code.exe", root);
            CoTaskMemFree(root);
            if (GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) return utf8_from_wide(out, cap, exe) > 0;
        }
    }
    return false;
}

// Paths reaching an editor / Explorer / the shell come from repositories (file names, history entries): absolute,
// no "..", streams or device names (core/pathsafe.h), so "repo\..\..\x" or "repo\a:evil.exe" never leave the tree.
static bool check_path(const char* path, Err* err) {
    if (path && path_abs_safe(path)) return true;
    err_set(err, "Refusing to open \"%s\": not a plain path inside a folder.", path ? path : "");
    return false;
}

static bool is_dir(const char* path) {
    wchar_t w[MAX_PATH * 4];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path)) return false;
    const DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// Explorer on a folder ("explore" only ever browses; "open" on a name could pick a program).
static bool explore(const char* dir) {
    wchar_t w[MAX_PATH * 4];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), dir)) return false;
    for (wchar_t* p = w; *p; ++p)
        if (*p == L'/') *p = L'\\';
    return (INT_PTR)ShellExecuteW(nullptr, L"explore", w, nullptr, nullptr, SW_SHOWNORMAL) > 32;
}

bool ext_open_default(const char* path, Err* err) {
    if (!check_path(path, err)) return false;
    if (is_dir(path)) {
        if (explore(path)) return true;
        err_set(err, "Explorer could not open \"%s\".", path);
        return false;
    }
    if (path_opens_as_program(path)) {
        err_set(err, "\"%s\" is a program, script or shortcut type: opening it would run it, so it is not opened with its "
                     "default program. Use \"Show in Explorer\" or set an editor in Options.", path);
        return false;
    }
    wchar_t w[MAX_PATH * 4];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path)) {
        err_set(err, "Bad path");
        return false;
    }
    for (wchar_t* p = w; *p; ++p)
        if (*p == L'/') *p = L'\\';
    const HINSTANCE h = ShellExecuteW(nullptr, L"open", w, nullptr, nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)h > 32) return true;
    err_set(err, "Windows has no default program for \"%s\" (error %d).", path, (int)(INT_PTR)h);
    return false;
}

// System32\notepad.exe by absolute path (never searched on PATH).
static bool find_notepad(char* out, u32 cap) {
    wchar_t sys[MAX_PATH], exe[MAX_PATH * 2];
    const UINT n = GetSystemDirectoryW(sys, ARRAY_COUNT(sys));
    if (!n || n >= ARRAY_COUNT(sys)) return false;
    swprintf(exe, ARRAY_COUNT(exe), L"%s\\notepad.exe", sys);
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES && utf8_from_wide(out, cap, exe) > 0;
}

bool ext_open_in_editor(const char* path, Err* err) {
    if (!check_path(path, err)) return false;
    if (g_settings.editor_cmd[0]) return run_template(g_settings.editor_cmd, path, true, nullptr, false, err);
    char code[MAX_PATH * 3];
    if (find_vscode(code, sizeof(code))) {
        const char* args[] = { path };
        return spawn(code, args, 1, nullptr, false, err);
    }
    // No editor: folders and an allowlist of plain documents / images with their default program (the user didn't
    // pick that program, so nothing whose handler could run it); anything else in Notepad.
    if (is_dir(path) || path_plain_document(path)) return ext_open_default(path, err);
    char notepad[MAX_PATH * 3];
    if (!find_notepad(notepad, sizeof(notepad))) {
        err_set(err, "No editor is set in Options and Notepad was not found.");
        return false;
    }
    const char* args[] = { path };
    return spawn(notepad, args, 1, nullptr, false, err);
}

bool ext_open_shell(const char* dir, Err* err) {
    if (!check_path(dir, err)) return false;
    if (g_settings.shell_cmd[0]) return run_template(g_settings.shell_cmd, dir, false, dir, false, err);
    char wt[MAX_PATH * 3];
    if (proc_find_exe("wt", wt, sizeof(wt))) {
        // "-d ." + the folder as working directory: wt splits every argument on ';' (even quoted), so the folder
        // name itself never goes on its command line.
        const char* args[] = { "-d", "." };
        return spawn(wt, args, 2, dir, false, err);
    }
    // cmd.exe looks for programs in the current folder before PATH: a repository's git.bat would run on "git".
    const char* env[] = { "NoDefaultCurrentDirectoryInExePath=1" };
    ProcOpts o = {};
    o.exe = "cmd";
    o.cwd = dir;
    o.env = env;
    o.env_count = 1;
    o.new_console = true;
    char e[256];
    if (proc_spawn(&o, e, sizeof(e))) return true;
    err_set(err, "Could not start cmd: %s", e);
    return false;
}

bool ext_show_in_explorer(const char* path, Err* err) {
    if (!check_path(path, err)) return false;
    wchar_t w[MAX_PATH * 2];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path)) { err_set(err, "Bad path"); return false; }
    for (wchar_t* p = w; *p; ++p)
        if (*p == L'/') *p = L'\\';
    const DWORD attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        err_set(err, "\"%s\" does not exist.", path);
        return false;
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        if (explore(path)) return true;
    } else {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(w, nullptr, &pidl, 0, nullptr))) {
            const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            CoTaskMemFree(pidl);
            if (SUCCEEDED(hr)) return true;
        }
    }
    err_set(err, "Explorer could not open \"%s\".", path);
    return false;
}

bool ext_open_url(const char* url, Err* err) {
    // URLs come from GitHub's API (check details, pull requests) and remote URLs: http(s) only, and nothing a
    // browser's command line could split into extra arguments.
    if (!url_web_safe(url)) {
        err_set(err, "Not opened: \"%.300s\" is not a plain web address.", url ? url : "");
        return false;
    }
    if (shell_open(url)) return true;
    err_set(err, "No browser could open %s", url);
    return false;
}

void ext_editor_describe(char* out, u32 cap) {
    char buf[2048];
    const char* argv[16];
    if (g_settings.editor_cmd[0]) {
        const u32 n = ext_split_command(g_settings.editor_cmd, "{path}", true, buf, sizeof(buf), argv, ARRAY_COUNT(argv));
        char exe[MAX_PATH * 3];
        if (!n) snprintf(out, cap, "Invalid command line");
        else if (proc_find_exe(argv[0], exe, sizeof(exe))) snprintf(out, cap, "%s", exe);
        else snprintf(out, cap, "%s not found on PATH", argv[0]);
        return;
    }
    char code[MAX_PATH * 3];
    if (find_vscode(code, sizeof(code))) snprintf(out, cap, "Visual Studio Code (%s)", code);
    else snprintf(out, cap, "Notepad (plain documents and images: their default program)");
}

void ext_shell_describe(char* out, u32 cap) {
    char exe[MAX_PATH * 3];
    if (g_settings.shell_cmd[0]) {
        char buf[2048];
        const char* argv[16];
        const u32 n = ext_split_command(g_settings.shell_cmd, "{path}", false, buf, sizeof(buf), argv, ARRAY_COUNT(argv));
        if (!n) snprintf(out, cap, "Invalid command line");
        else if (proc_find_exe(argv[0], exe, sizeof(exe))) snprintf(out, cap, "%s", exe);
        else snprintf(out, cap, "%s not found on PATH", argv[0]);
        return;
    }
    if (proc_find_exe("wt", exe, sizeof(exe))) snprintf(out, cap, "Windows Terminal (%s)", exe);
    else snprintf(out, cap, "Command Prompt (cmd.exe)");
}
