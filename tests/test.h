#pragma once
// Minimal test harness: self-registering tests and CHECK macros that count and report failures.
// lw-gh-tests [filter...] [-j N] [-v] [-k] [-l]: runs every test whose label contains one of the filters (all without
// one). By default each test runs in a child process of its own, N at a time (tests/test_parallel.cpp); -j 1 runs
// them one after another in this process.
//
// Isolation: main() points GIT_CONFIG_GLOBAL at an empty file in the test temp dir, sets GIT_CONFIG_NOSYSTEM=1 and a
// fixed author / committer identity + dates, so the user's git config never affects (or is touched by) a test.
#include "core/vec.h"
#include <atomic>

extern std::atomic<u32> g_checks, g_failures;      // CHECK may run on a test's worker threads
extern bool g_verbose;

void check_failed(const char* file, int line, const char* fmt, ...) PRINTF_FMT(3, 4);

#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) check_failed(__FILE__, __LINE__, "%s", #cond);     \
    } while (0)

#define CHECKF(cond, ...)                                               \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) check_failed(__FILE__, __LINE__, __VA_ARGS__);     \
    } while (0)

// Self-registering tests: `TEST(test_status_basic, "git status basic") { CHECK(...); }` anywhere in tests/*.cpp.
struct TestReg {
    const char* name;
    void (*fn)();
    TestReg* next;
};
void test_register(TestReg* r);
struct TestAutoReg {
    TestAutoReg(TestReg* r) { test_register(r); }
};
#define TEST(fn_name, label)                                            \
    static void fn_name();                                              \
    static TestReg fn_name##_reg = { label, fn_name, nullptr };         \
    static TestAutoReg fn_name##_auto(&fn_name##_reg);                  \
    static void fn_name()

// ---- fixtures (tests/test_util.cpp) ----

// A fresh empty directory %TEMP%\lw-gh-tests\<pid>\<name> (UTF-8 path into buf). Removed at exit unless -k.
const char* test_dir(const char* name, char* buf, u32 cap);
// `dir/rel` (forward or back slashes) into buf.
const char* test_path(const char* dir, const char* rel, char* buf, u32 cap);
// Writes bytes to dir/rel, creating parent directories.
bool test_write(const char* dir, const char* rel, const char* text);
bool test_write_bytes(const char* dir, const char* rel, const void* data, u32 size);
// Reads dir/rel into out (NUL-terminated); false when missing.
bool test_read(const char* dir, const char* rel, Vec<char>* out);
bool test_exists(const char* dir, const char* rel);
// Runs git in dir with the null-terminated argument list: test_git(dir, "commit", "-m", "x", nullptr).
// Fails the current test (with git's stderr) when git exits non-zero. Returns success.
bool test_git(const char* dir, ...);
// Same, captures stdout (trailing newline trimmed) into out.
bool test_git_out(const char* dir, Vec<char>* out, ...);
// A repo in a fresh test_dir: `git init -b main`, with one commit of README.md when `commit` is set.
const char* test_repo(const char* name, bool commit, char* buf, u32 cap);
// A bare repo usable as a remote ("origin"); returns its path.
const char* test_bare_repo(const char* name, char* buf, u32 cap);
