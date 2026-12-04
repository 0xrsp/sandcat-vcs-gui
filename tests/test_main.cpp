#include "test.h"
#include "core/file.h"
#include "core/timer.h"
#include "git/git.h"
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

u32 g_checks, g_failures;
bool g_verbose;
static const char* s_current;
static TestReg* s_first;
static TestReg* s_last;

void test_register(TestReg* r) {
    r->next = nullptr;
    if (s_last) s_last->next = r;
    else s_first = r;
    s_last = r;
}

void check_failed(const char* file, int line, const char* fmt, ...) {
    ++g_failures;
    const char* base = strrchr(file, '\\');
    if (!base) base = strrchr(file, '/');
    fprintf(stderr, "  FAIL [%s] %s:%d: ", s_current ? s_current : "?", base ? base + 1 : file, line);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void test_util_init();
void test_util_cleanup(bool keep);

static bool matches(const char* name, int argc, char** argv) {
    bool any = false;
    for (int i = 1; i < argc; ++i) {
        if (argv[i][0] == '-') continue;
        any = true;
        if (strstr(name, argv[i])) return true;
    }
    return !any;
}

int wmain(int argc, wchar_t** wargv) {
    SetConsoleOutputCP(CP_UTF8);
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    bool list = false, keep = false;
    for (int i = 0; i < argc; ++i) {
        const u32 cap = (u32)wcslen(wargv[i]) * 3 + 1;
        argv[i] = (char*)malloc(cap);
        utf8_from_wide(argv[i], cap, wargv[i]);
        if (!strcmp(argv[i], "-v")) g_verbose = true;
        if (!strcmp(argv[i], "-l")) list = true;
        if (!strcmp(argv[i], "-k")) keep = true;
    }
    if (list) {
        for (TestReg* t = s_first; t; t = t->next) printf("%s\n", t->name);
        return 0;
    }
    test_util_init();
    if (!git_env_init(nullptr)) {
        fprintf(stderr, "git: %s\n", g_git.error);
        return 2;
    }
    u32 ran = 0, failed_tests = 0;
    const f64 t0 = timer_now();
    for (TestReg* t = s_first; t; t = t->next) {
        if (!matches(t->name, argc, argv)) continue;
        s_current = t->name;
        const u32 before = g_failures;
        const f64 s = timer_now();
        t->fn();
        ++ran;
        const bool ok = g_failures == before;
        if (!ok) ++failed_tests;
        if (g_verbose || !ok) printf("%s %-48s %7.0f ms\n", ok ? "ok  " : "FAIL", t->name, (timer_now() - s) * 1000.0);
    }
    s_current = nullptr;
    test_util_cleanup(keep);
    printf("%u tests, %u checks, %u failures (%u tests failed) in %.1f s\n", ran, g_checks, g_failures, failed_tests,
           timer_now() - t0);
    return g_failures ? 1 : 0;
}
