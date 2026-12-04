#include "test.h"
#include "core/proc.h"
#include "git/git.h"
#include <string.h>
#include <wchar.h>

TEST(test_proc_quote, "proc argument quoting") {
    struct Case { const wchar_t* arg; const wchar_t* want; };
    const Case cases[] = {
        { L"plain", L"plain" },
        { L"", L"\"\"" },
        { L"a b", L"\"a b\"" },
        { L"say \"hi\"", L"\"say \\\"hi\\\"\"" },
        { L"C:\\dir with space\\", L"\"C:\\dir with space\\\\\"" },
        { L"back\\\\slash", L"back\\\\slash" },
    };
    for (const Case& c : cases) {
        Vec<wchar_t> cmd = {};
        proc_quote_arg(&cmd, c.arg);
        CHECKF(cmd.data && wcscmp(cmd.data, c.want) == 0, "quote(%ls) = %ls, want %ls", c.arg, cmd.data ? cmd.data : L"", c.want);
        vec_free(&cmd);
    }
}

TEST(test_proc_git_version, "proc runs git, captures stdout") {
    const char* args[] = { "--version" };
    ProcResult r;
    CHECK(git_simple(nullptr, args, 1, &r));
    CHECK(r.started && r.exit_code == 0);
    CHECK(strstr(r.out.data, "git version") != nullptr);
    proc_result_free(&r);
}

TEST(test_proc_stdin_stderr, "proc stdin + stderr + exit code") {
    char dir[1024];
    test_repo("proc_stdin", false, dir, sizeof(dir));
    // `git hash-object --stdin` reads stdin; the sha of "hello\n" is fixed.
    const char* args[] = { "hash-object", "--stdin" };
    GitRun g = {};
    g.cwd = dir;
    g.args = args;
    g.arg_count = 2;
    g.stdin_data = (const u8*)"hello\n";
    g.stdin_size = 6;
    ProcResult r;
    CHECK(git_run(&g, &r));
    CHECK(strncmp(r.out.data, "ce013625030ba8dba906f756967f9e9ca394464a", 40) == 0);
    proc_result_free(&r);

    const char* bad[] = { "rev-parse", "--verify", "no-such-ref" };
    CHECK(!git_simple(dir, bad, 3, &r));
    CHECK(r.started && r.exit_code != 0);
    char msg[512];
    git_error_text(&r, msg, sizeof(msg));
    CHECKF(strstr(msg, "fatal") != nullptr, "error text: %s", msg);
    proc_result_free(&r);
}

TEST(test_proc_missing_exe, "proc missing exe") {
    const char* args[] = { "x" };
    ProcOpts o = {};
    o.exe = "lw-gh-definitely-not-an-exe";
    o.args = args;
    o.arg_count = 1;
    ProcResult r;
    CHECK(!proc_run(&o, &r));
    CHECK(!r.started && r.error[0]);
    proc_result_free(&r);
}

TEST(test_proc_cancel, "proc cancel kills the tree") {
    // Cancel already set: the run either finishes before the first 20 ms poll or is killed. (Cancelling a real slow
    // operation is covered by the clone / fetch tests in test_remote.cpp.)
    char dir[1024];
    test_repo("proc_cancel", false, dir, sizeof(dir));
    std::atomic<bool> cancel{ true };
    const char* args[] = { "--version" };
    GitRun g = {};
    g.cwd = dir;
    g.args = args;
    g.arg_count = 1;
    g.cancel = &cancel;
    ProcResult r;
    const bool ok = git_run(&g, &r);
    // Either it finished before the first cancel check (fast exe) or it was cancelled; never both.
    CHECK(ok != r.cancelled);
    proc_result_free(&r);
}
