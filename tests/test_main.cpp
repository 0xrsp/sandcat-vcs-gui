// lw-gh-tests [filter...] [-j N] [-v] [-k] [-l]
//   filter   only tests whose label contains one of the substrings
//   -j N     N test processes at a time (default: half the logical processors, at most 8); -j 1 runs everything in
//            this process, as does a single selected test or a debugger
//   -v       a line per test (+ the slowest ones); -k keeps the temp repositories; -l lists the labels
//   --one L  (internal) child of a parallel run: runs the test labelled exactly L
#include "test.h"
#include "core/file.h"
#include "core/timer.h"
#include "git/git.h"
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

std::atomic<u32> g_checks, g_failures;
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
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    // One call per line: checks may fail on several threads at once.
    fprintf(stderr, "  FAIL [%s] %s:%d: %s\n", s_current ? s_current : "?", base ? base + 1 : file, line, msg);
}

void test_util_init();
void test_util_cleanup(bool keep);
u32 par_default_jobs();
void par_child_setup();
void par_child_result();
u32 par_run(const char* const* names, u32 count, u32 jobs, bool keep);

// report: print the "ok / FAIL label ms" line (the parallel runner prints its own for a child).
static void run_one(TestReg* t, bool report, u32* failed_tests) {
    s_current = t->name;
    const u32 before = g_failures;
    const f64 s = timer_now();
    t->fn();
    const bool ok = g_failures == before;
    if (!ok) ++*failed_tests;
    if (report && (g_verbose || !ok)) printf("%s %-48s %7.0f ms\n", ok ? "ok  " : "FAIL", t->name, (timer_now() - s) * 1000.0);
    s_current = nullptr;
}

int wmain(int argc, wchar_t** wargv) {
    SetConsoleOutputCP(CP_UTF8);
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    bool list = false, keep = false;
    const char* one = nullptr;
    u32 jobs = 0;           // 0 = default
    const char* filters[64];
    u32 filter_count = 0;
    for (int i = 0; i < argc; ++i) {
        const u32 cap = (u32)wcslen(wargv[i]) * 3 + 1;
        argv[i] = (char*)malloc(cap);
        utf8_from_wide(argv[i], cap, wargv[i]);
    }
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (!strcmp(a, "-v")) g_verbose = true;
        else if (!strcmp(a, "-l")) list = true;
        else if (!strcmp(a, "-k")) keep = true;
        else if (!strcmp(a, "--one") && i + 1 < argc) one = argv[++i];
        else if (!strncmp(a, "-j", 2)) {
            const char* n = a[2] ? a + 2 : i + 1 < argc ? argv[++i] : "";
            jobs = (u32)strtoul(n, nullptr, 10);
            if (!jobs || jobs > 64) {
                fprintf(stderr, "-j needs a number from 1 to 64\n");
                return 2;
            }
        } else if (a[0] != '-' && filter_count < ARRAY_COUNT(filters)) {
            filters[filter_count++] = a;
        }
    }
    if (list) {
        for (TestReg* t = s_first; t; t = t->next) printf("%s\n", t->name);
        return 0;
    }

    if (one) {
        par_child_setup();
        TestReg* t = s_first;
        while (t && strcmp(t->name, one)) t = t->next;
        if (!t) {
            fprintf(stderr, "no test labelled '%s'\n", one);
            return 2;
        }
        test_util_init();
        if (!git_env_init(nullptr)) {
            fprintf(stderr, "git: %s\n", g_git.error);
            return 2;
        }
        u32 failed = 0;
        run_one(t, false, &failed);
        test_util_cleanup(keep);
        par_child_result();
        return g_failures ? 1 : 0;
    }

    if (!git_env_init(nullptr)) {
        fprintf(stderr, "git: %s\n", g_git.error);
        return 2;
    }
    auto selected = [&](const char* name) {
        if (!filter_count) return true;
        for (u32 f = 0; f < filter_count; ++f)
            if (strstr(name, filters[f])) return true;
        return false;
    };
    Vec<TestReg*> picked = {};
    Vec<const char*> names = {};
    u32 dup_labels = 0;
    for (TestReg* t = s_first; t; t = t->next) {
        for (TestReg* u = t->next; u; u = u->next)
            if (!strcmp(t->name, u->name)) {
                fprintf(stderr, "  FAIL duplicate test label '%s' (--one needs unique labels)\n", t->name);
                ++dup_labels;
            }
        if (!selected(t->name)) continue;
        vec_push(&picked, t);
        vec_push(&names, t->name);
    }
    if (!jobs) jobs = IsDebuggerPresent() ? 1 : par_default_jobs();

    u32 failed_tests = 0;
    const f64 t0 = timer_now();
    if (jobs > 1 && picked.count > 1) {
        failed_tests = par_run(names.data, names.count, jobs, keep);
    } else {
        jobs = 1;
        test_util_init();
        for (u32 i = 0; i < picked.count; ++i) run_one(picked.data[i], true, &failed_tests);
        test_util_cleanup(keep);
    }
    g_failures += dup_labels;
    printf("%u tests, %u checks, %u failures (%u tests failed) in %.1f s (%u at a time)\n", picked.count, g_checks.load(),
           g_failures.load(), failed_tests, timer_now() - t0, jobs);
    vec_free(&picked);
    vec_free(&names);
    return g_failures ? 1 : 0;
}
