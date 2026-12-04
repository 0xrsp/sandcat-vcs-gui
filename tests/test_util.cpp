#include "test.h"
#include "core/file.h"
#include "git/git.h"
#include <windows.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static char s_root[1024];       // %TEMP%\lw-gh-tests\<pid>

static void to_backslashes(char* p) {
    for (; *p; ++p)
        if (*p == '/') *p = '\\';
}

static bool mkdirs(const char* path8) {
    wchar_t w[2048];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path8)) return false;
    for (wchar_t* p = w + 3; *p; ++p) {
        if (*p != L'\\') continue;
        *p = 0;
        CreateDirectoryW(w, nullptr);
        *p = L'\\';
    }
    return CreateDirectoryW(w, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static void remove_tree(const char* path8) {
    wchar_t w[2048] = {};
    if (!wide_from_utf8(w, ARRAY_COUNT(w) - 1, path8)) return;
    w[wcslen(w) + 1] = 0;       // double-NUL list
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = w;
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}

const char* test_temp_base(char* buf, u32 cap) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    char t8[MAX_PATH * 3];
    utf8_from_wide(t8, sizeof(t8), tmp);
    snprintf(buf, cap, "%slw-gh-tests\\%lu", t8, GetCurrentProcessId());
    return buf;
}

void test_remove_tree(const char* path) { remove_tree(path); }

void test_util_init() {
    test_temp_base(s_root, sizeof(s_root));
    // A child of a parallel run gets its directory from the runner (removed by it even after a crash).
    wchar_t given[MAX_PATH];
    const DWORD gl = GetEnvironmentVariableW(L"LWGH_TEST_ROOT", given, MAX_PATH);
    if (gl && gl < MAX_PATH) utf8_from_wide(s_root, sizeof(s_root), given);
    mkdirs(s_root);
    // Isolate every git child from the user's configuration and pin identity / dates (deterministic shas).
    char global[1200];
    snprintf(global, sizeof(global), "%s\\gitconfig", s_root);
    FILE* f = fopen(global, "wb");
    if (f) {
        fputs("[init]\n\tdefaultBranch = main\n[core]\n\tautocrlf = false\n\tfsmonitor = false\n[commit]\n\tgpgsign = false\n", f);
        fclose(f);
    }
    wchar_t wglobal[1200];
    wide_from_utf8(wglobal, ARRAY_COUNT(wglobal), global);
    SetEnvironmentVariableW(L"GIT_CONFIG_GLOBAL", wglobal);
    SetEnvironmentVariableW(L"GIT_CONFIG_NOSYSTEM", L"1");
    SetEnvironmentVariableW(L"GIT_AUTHOR_NAME", L"Test Author");
    SetEnvironmentVariableW(L"GIT_AUTHOR_EMAIL", L"author@example.com");
    SetEnvironmentVariableW(L"GIT_COMMITTER_NAME", L"Test Committer");
    SetEnvironmentVariableW(L"GIT_COMMITTER_EMAIL", L"committer@example.com");
    SetEnvironmentVariableW(L"GIT_AUTHOR_DATE", L"1767225600 +0000");      // 2026-01-01
    SetEnvironmentVariableW(L"GIT_COMMITTER_DATE", L"1767225600 +0000");
}

void test_util_cleanup(bool keep) {
    if (keep) printf("kept test files in %s\n", s_root);
    else remove_tree(s_root);
}

const char* test_dir(const char* name, char* buf, u32 cap) {
    snprintf(buf, cap, "%s\\%s", s_root, name);
    to_backslashes(buf);
    remove_tree(buf);
    mkdirs(buf);
    return buf;
}

const char* test_path(const char* dir, const char* rel, char* buf, u32 cap) {
    snprintf(buf, cap, "%s\\%s", dir, rel);
    to_backslashes(buf);
    return buf;
}

bool test_write_bytes(const char* dir, const char* rel, const void* data, u32 size) {
    char path[2048];
    test_path(dir, rel, path, sizeof(path));
    if (char* slash = strrchr(path, '\\')) {
        *slash = 0;
        mkdirs(path);
        *slash = '\\';
    }
    wchar_t w[2048];
    wide_from_utf8(w, ARRAY_COUNT(w), path);
    FILE* f = _wfopen(w, L"wb");
    if (!f) {
        CHECKF(false, "cannot write %s", path);
        return false;
    }
    fwrite(data, 1, size, f);
    fclose(f);
    return true;
}

bool test_write(const char* dir, const char* rel, const char* text) {
    return test_write_bytes(dir, rel, text, (u32)strlen(text));
}

bool test_read(const char* dir, const char* rel, Vec<char>* out) {
    out->count = 0;
    char path[2048];
    test_path(dir, rel, path, sizeof(path));
    wchar_t w[2048];
    wide_from_utf8(w, ARRAY_COUNT(w), path);
    FILE* f = _wfopen(w, L"rb");
    if (!f) return false;
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        vec_reserve(out, out->count + (u32)n + 1);
        memcpy(out->data + out->count, chunk, n);
        out->count += (u32)n;
    }
    fclose(f);
    vec_reserve(out, out->count + 1);
    out->data[out->count] = 0;
    return true;
}

bool test_exists(const char* dir, const char* rel) {
    char path[2048];
    test_path(dir, rel, path, sizeof(path));
    wchar_t w[2048];
    wide_from_utf8(w, ARRAY_COUNT(w), path);
    return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

static bool run_git_va(const char* dir, Vec<char>* out, va_list ap) {
    const char* args[64];
    u32 n = 0;
    while (n < ARRAY_COUNT(args)) {
        const char* a = va_arg(ap, const char*);
        if (!a) break;
        args[n++] = a;
    }
    ProcResult r;
    const bool ok = git_simple(dir, args, n, &r);
    if (!ok) {
        char msg[1024];
        git_error_text(&r, msg, sizeof(msg));
        CHECKF(false, "git %s failed in %s: %s", n ? args[0] : "", dir, msg);
    }
    if (out) {
        out->count = 0;
        u32 len = r.out.count;
        while (len && (r.out.data[len - 1] == '\n' || r.out.data[len - 1] == '\r')) --len;
        vec_reserve(out, len + 1);
        memcpy(out->data, r.out.data, len);
        out->data[len] = 0;
        out->count = len;
    }
    proc_result_free(&r);
    return ok;
}

bool test_git(const char* dir, ...) {
    va_list ap;
    va_start(ap, dir);
    const bool ok = run_git_va(dir, nullptr, ap);
    va_end(ap);
    return ok;
}

bool test_git_out(const char* dir, Vec<char>* out, ...) {
    va_list ap;
    va_start(ap, out);
    const bool ok = run_git_va(dir, out, ap);
    va_end(ap);
    return ok;
}

const char* test_repo(const char* name, bool commit, char* buf, u32 cap) {
    test_dir(name, buf, cap);
    test_git(buf, "init", "-q", "-b", "main", nullptr);
    if (commit) {
        test_write(buf, "README.md", "# test\n");
        test_git(buf, "add", "README.md", nullptr);
        test_git(buf, "commit", "-q", "-m", "Initial commit", nullptr);
    }
    return buf;
}

const char* test_bare_repo(const char* name, char* buf, u32 cap) {
    test_dir(name, buf, cap);
    test_git(buf, "init", "-q", "--bare", "-b", "main", nullptr);
    return buf;
}
