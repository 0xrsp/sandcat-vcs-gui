#pragma once
// End-to-end GUI tests (tests/test_e2e*.cpp): start build/<preset>/lw-gh-gui.exe on a temp repository with a --script
// (app/dev_script.h), wait for it to exit, then check the repository with git and the final state JSON.
#include "test.h"
#include "core/json.h"

struct E2eRun {
    int exit_code;
    Vec<char> log;              // the GUI's stderr (script progress, failures, error dialogs)
    JsonDoc state;              // the state dump taken after the last step
    bool has_state;
    bool focus_stolen;          // the GUI window became the foreground window while it ran
};

// lw-gh-gui.exe next to lw-gh-tests.exe. False (and a "skipped" note naming `test`) when it isn't there.
bool e2e_gui_available(const char* test);
// Runs the GUI with `--no-ini [--repo <repo>] --script "<script>;state:<file>;exit"` (repo may be null) and an empty
// gh config (never the user's GitHub login). Fails the test with the GUI's log when it doesn't exit with 0.
bool e2e_run(const char* repo, const char* script, E2eRun* out);
// Same with an expected exit code (2 failed step, 3 timeout) and the script timeout; no state dump is required.
bool e2e_run_ex(const char* repo, const char* script, E2eRun* out, int want_exit, u32 timeout_ms);
void e2e_free(E2eRun* r);
// A member of the final state ("" / 0 when missing).
const char* e2e_str(const E2eRun* r, const char* key);
u64 e2e_num(const E2eRun* r, const char* key);
// A temp repository on main with user.name / user.email set (the GUI reads the identity from the config) and one
// commit of README.md when `commit`.
const char* e2e_repo(const char* name, bool commit, char* buf, u32 cap);
// Trimmed stdout of a git command in dir ("" on failure, which also fails the test).
const char* e2e_git(const char* dir, Vec<char>* out, const char* a0, const char* a1 = nullptr, const char* a2 = nullptr,
                    const char* a3 = nullptr);
