// Parallel test runs: every selected test in a child process of its own (`lw-gh-tests --one "<label>"`), N at a time.
// A process per test keeps process-wide state apart (environment, temp root, counters) and turns a crash or a hang
// into one failed test. Children run through core/proc (no console; the job kills a timed-out child's whole tree),
// each with its own temp root under the runner's; output is captured and printed per test in table order.
#include "test.h"
#include "core/file.h"
#include "core/proc.h"
#include "core/timer.h"
#include <windows.h>
#include <crtdbg.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Last line a child prints; without it the test didn't finish.
static const char RESULT_TAG[] = "@@lwgh-test-result ";

void test_remove_tree(const char* path);
const char* test_temp_base(char* buf, u32 cap);

namespace {

struct ParTest {
    const char* name;
    ProcResult r;
    u32 checks, failures;
    f64 seconds;
    char note[200];             // why the process counts as failed beyond its own checks
    HANDLE done;                // event: the fields above are final
};

struct ParRun {
    ParTest* tests;
    u32 count;
    std::atomic<u32> next;
    char exe[1024];
    char root[1024];
    bool verbose, keep;
    u32 timeout_ms;
};

// Takes the result line off the end of the output. A missing one (crash, timeout, exit()) is a failure.
void par_parse_result(ParTest* t) {
    Vec<char>* out = &t->r.out;
    char* tag = nullptr;
    for (char* p = out->data; p && (p = strstr(p, RESULT_TAG)) != nullptr; ++p) tag = p;
    if (tag && sscanf_s(tag + sizeof(RESULT_TAG) - 1, "%u %u", &t->checks, &t->failures) == 2) {
        if (tag > out->data && tag[-1] == '\n') --tag;
        *tag = 0;
        out->count = (u32)(tag - out->data);
        if (t->r.exit_code == (t->failures ? 1u : 0u)) return;
    }
    if (t->r.timed_out) snprintf(t->note, sizeof(t->note), "the test process was killed after %s", t->r.error);
    else if (!t->r.started) snprintf(t->note, sizeof(t->note), "the test process did not start: %s", t->r.error);
    else snprintf(t->note, sizeof(t->note), "the test process ended with code 0x%X without a result", t->r.exit_code);
    ++t->failures;
}

DWORD WINAPI par_worker(void* param) {
    ParRun* run = (ParRun*)param;
    for (;;) {
        const u32 i = run->next.fetch_add(1);
        if (i >= run->count) return 0;
        ParTest* t = &run->tests[i];
        char env_root[1200];
        snprintf(env_root, sizeof(env_root), "LWGH_TEST_ROOT=%s\\%u", run->root, i);
        const char* env[] = { env_root };
        const char* args[4];
        u32 n = 0;
        args[n++] = "--one";
        args[n++] = t->name;
        if (run->verbose) args[n++] = "-v";
        if (run->keep) args[n++] = "-k";
        ProcOpts o = {};
        o.exe = run->exe;
        o.args = args;
        o.arg_count = n;
        o.env = env;
        o.env_count = 1;
        o.timeout_ms = run->timeout_ms;
        const f64 t0 = timer_now();
        proc_run(&o, &t->r);
        t->seconds = timer_now() - t0;
        par_parse_result(t);
        SetEvent(t->done);
    }
}

// Prints captured text without trailing blank lines (CRLF -> LF).
void print_output(const char* s, u32 n) {
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) --n;
    while (n && (s[0] == '\n' || s[0] == '\r')) ++s, --n;
    for (u32 i = 0; i < n; ++i)
        if (s[i] != '\r') fputc(s[i], stdout);
    if (n) fputc('\n', stdout);
}

}  // namespace

u32 par_default_jobs() {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const u32 n = si.dwNumberOfProcessors / 2;      // each test runs git children of its own
    return n < 1 ? 1 : n > 8 ? 8 : n;
}

void par_child_setup() {
    // One stream for the runner (stderr's FAIL lines stay in order with stdout), unbuffered so a crash loses nothing.
    fflush(stdout);
    fflush(stderr);
    _dup2(_fileno(stdout), _fileno(stderr));
    setvbuf(stdout, nullptr, _IONBF, 0);
    // A crash ends the process instead of waiting for a dialog nobody sees.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
}

void par_child_result() {
    fflush(stderr);
    printf("\n%s%u %u\n", RESULT_TAG, g_checks.load(), g_failures.load());
    fflush(stdout);
}

u32 par_run(const char* const* names, u32 count, u32 jobs, bool keep) {
    static ParRun run;
    run.count = count;
    run.verbose = g_verbose;
    run.keep = keep;
    run.timeout_ms = 300000;
    run.tests = (ParTest*)calloc(count, sizeof(ParTest));
    if (!run.tests) {
        check_failed(__FILE__, __LINE__, "out of memory");
        return 1;
    }
    wchar_t wexe[MAX_PATH];
    const DWORD wl = GetModuleFileNameW(nullptr, wexe, MAX_PATH);
    if (!wl || wl >= MAX_PATH || !utf8_from_wide(run.exe, sizeof(run.exe), wexe)) {
        check_failed(__FILE__, __LINE__, "cannot find the test executable's path");
        free(run.tests);
        return 1;
    }
    test_temp_base(run.root, sizeof(run.root));
    for (u32 i = 0; i < count; ++i) {
        run.tests[i].name = names[i];
        run.tests[i].done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    if (jobs > count) jobs = count;
    u32 started = 0;
    for (u32 i = 0; i < jobs; ++i)
        if (HANDLE h = CreateThread(nullptr, 0, par_worker, &run, 0, nullptr)) {
            CloseHandle(h);
            ++started;
        }
    if (!started) par_worker(&run);

    u32 failed_tests = 0;
    for (u32 i = 0; i < count; ++i) {
        ParTest* t = &run.tests[i];
        WaitForSingleObject(t->done, INFINITE);
        const bool ok = t->failures == 0;
        if (!ok) ++failed_tests;
        if (g_verbose || !ok) printf("%s %-48s %7.0f ms\n", ok ? "ok  " : "FAIL", t->name, t->seconds * 1000.0);
        print_output(t->r.out.data, t->r.out.count);
        print_output(t->r.err.data, t->r.err.count);
        if (t->note[0]) printf("  FAIL [%s] %s\n", t->name, t->note);
        fflush(stdout);
        g_checks += t->checks;
        g_failures += t->failures;
        proc_result_free(&t->r);
        CloseHandle(t->done);
    }
    if (g_verbose) {
        printf("slowest:\n");
        for (u32 k = 0; k < 5 && k < count; ++k) {
            u32 best = 0;
            for (u32 i = 1; i < count; ++i)
                if (run.tests[i].seconds > run.tests[best].seconds) best = i;
            printf("  %6.1f s  %s\n", run.tests[best].seconds, run.tests[best].name);
            run.tests[best].seconds = -1.0;
        }
    }
    // The failures again: in a long log they are easy to miss.
    for (u32 i = 0; i < count; ++i)
        if (run.tests[i].failures) printf("  FAILED  %s (%u)\n", run.tests[i].name, run.tests[i].failures);
    if (keep) printf("kept test files in %s\n", run.root);
    else test_remove_tree(run.root);
    free(run.tests);
    return failed_tests;
}
