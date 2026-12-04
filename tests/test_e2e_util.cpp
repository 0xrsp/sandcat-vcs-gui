// Helpers of the end-to-end GUI tests (e2e.h).
#include "e2e.h"
#include "core/file.h"
#include "core/proc.h"
#include <windows.h>
#include <atomic>
#include <stdio.h>
#include <string.h>

static bool gui_path(char* out, u32 cap) {
    wchar_t w[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, w, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    wchar_t* slash = wcsrchr(w, L'\\');
    if (!slash) return false;
    wcscpy_s(slash + 1, (size_t)(w + MAX_PATH - slash - 1), L"lw-gh-gui.exe");
    if (GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) return false;
    return utf8_from_wide(out, cap, w) != 0;
}

bool e2e_gui_available(const char* test) {
    char p[MAX_PATH * 3];
    if (gui_path(p, sizeof(p))) return true;
    printf("  skipped %s: lw-gh-gui.exe is not next to lw-gh-tests.exe\n", test);
    return false;
}

// ---- focus watch: the scripted window must never become the foreground window ---------------------------------------

namespace {
struct E2eFocusWatch {
    wchar_t exe[MAX_PATH];
    std::atomic<bool> stop;
    std::atomic<bool> stolen;
};
}  // namespace

static DWORD WINAPI focus_thread(void* p) {
    E2eFocusWatch* w = (E2eFocusWatch*)p;
    while (!w->stop.load()) {
        DWORD pid = 0;
        if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &pid);
        if (pid && pid != GetCurrentProcessId()) {
            if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                wchar_t img[MAX_PATH];
                DWORD len = MAX_PATH;
                if (QueryFullProcessImageNameW(h, 0, img, &len) && !_wcsicmp(img, w->exe)) w->stolen.store(true);
                CloseHandle(h);
            }
        }
        Sleep(25);
    }
    return 0;
}

// ---- running the GUI ----------------------------------------------------------------------------------------------------

bool e2e_run(const char* repo, const char* script, E2eRun* out) { return e2e_run_ex(repo, script, out, 0, 90000); }

bool e2e_run_ex(const char* repo, const char* script, E2eRun* out, int want_exit, u32 timeout_ms) {
    *out = {};
    out->exit_code = -1;
    char exe[MAX_PATH * 3];
    if (!gui_path(exe, sizeof(exe))) {
        CHECKF(false, "lw-gh-gui.exe not found");
        return false;
    }
    char dir[1024], state[1200], gh[1200], gh_env[1300];
    test_dir("e2e-run", dir, sizeof(dir));
    test_path(dir, "state.json", state, sizeof(state));
    test_path(dir, "gh", gh, sizeof(gh));
    CreateDirectoryA(gh, nullptr);
    snprintf(gh_env, sizeof(gh_env), "GH_CONFIG_DIR=%s", gh);
    Vec<char> full = {};
    buf_printf(&full, "%s\nstate:%s\nexit", script, state);
    vec_push(&full, '\0');

    char timeout[16];
    snprintf(timeout, sizeof(timeout), "%u", timeout_ms);
    const char* args[8];
    u32 n = 0;
    args[n++] = "--no-ini";
    if (repo) {
        args[n++] = "--repo";
        args[n++] = repo;
    }
    args[n++] = "--script";
    args[n++] = full.data;
    args[n++] = "--script-timeout";
    args[n++] = timeout;
    const char* env[] = { gh_env, "GH_PROMPT_DISABLED=1", "GIT_TERMINAL_PROMPT=0" };
    ProcOpts o = {};
    o.exe = exe;
    o.args = args;
    o.arg_count = n;
    o.env = env;
    o.env_count = ARRAY_COUNT(env);
    o.timeout_ms = 150000;

    E2eFocusWatch* watch = (E2eFocusWatch*)calloc(1, sizeof(E2eFocusWatch));
    wide_from_utf8(watch->exe, MAX_PATH, exe);
    HANDLE th = CreateThread(nullptr, 0, focus_thread, watch, 0, nullptr);
    ProcResult r = {};
    proc_run(&o, &r);
    watch->stop.store(true);
    if (th) {
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
    }
    out->focus_stolen = watch->stolen.load();
    free(watch);

    out->exit_code = r.started && !r.timed_out ? (int)r.exit_code : -1;
    const bool timed_out = r.timed_out;
    buf_append(&out->log, r.err.data ? r.err.data : "", r.err.count);
    vec_push(&out->log, '\0');
    Vec<char> js = {};
    if (test_read(dir, "state.json", &js)) out->has_state = json_parse(&out->state, js.data, js.count);
    vec_free(&js);
    proc_result_free(&r);
    vec_free(&full);
    if (g_verbose) printf("%s", out->log.data);
    CHECKF(out->exit_code == want_exit, "the GUI script ended with %d (expected %d)%s\n%s", out->exit_code, want_exit,
           timed_out ? " (killed after 150 s)" : "", out->log.data);
    CHECKF(out->has_state || want_exit != 0, "no state dump");
    CHECKF(!out->focus_stolen, "the scripted GUI window took the focus");
    return out->exit_code == want_exit && (out->has_state || want_exit != 0);
}

void e2e_free(E2eRun* r) {
    vec_free(&r->log);
    json_free(&r->state);
    *r = {};
}

const char* e2e_str(const E2eRun* r, const char* key) {
    if (!r->has_state) return "";
    return json_str(&r->state, json_get(&r->state, 0, key));
}

u64 e2e_num(const E2eRun* r, const char* key) {
    u64 v = 0;
    if (r->has_state) json_u64(&r->state, json_get(&r->state, 0, key), &v);
    return v;
}

const char* e2e_repo(const char* name, bool commit, char* buf, u32 cap) {
    test_repo(name, false, buf, cap);
    test_git(buf, "config", "user.name", "E2E Tester", nullptr);
    test_git(buf, "config", "user.email", "e2e@example.com", nullptr);
    if (commit) {
        test_write(buf, "README.md", "# test\n");
        test_git(buf, "add", "README.md", nullptr);
        test_git(buf, "commit", "-q", "-m", "Initial commit", nullptr);
    }
    return buf;
}

const char* e2e_git(const char* dir, Vec<char>* out, const char* a0, const char* a1, const char* a2, const char* a3) {
    const bool ok = test_git_out(dir, out, a0, a1, a2, a3, nullptr);
    if (!ok || !out->data) {
        vec_reserve(out, 1);
        out->data[0] = 0;
        out->count = 0;
    }
    return out->data;
}
