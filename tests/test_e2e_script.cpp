// End-to-end: the script harness's own failure reporting (app/dev_script.h exit codes).
#include "e2e.h"
#include <string.h>

TEST(test_e2e_script_errors, "e2e: script errors (exit codes 2 / 3)") {
    if (!e2e_gui_available("e2e script errors")) return;
    char repo[1024];
    e2e_repo("e2e-script", true, repo, sizeof(repo));
    E2eRun r;
    // Unknown step: refused before the window opens.
    e2e_run_ex(repo, "frobnicate:x", &r, 2, 10000);
    CHECKF(strstr(r.log.data, "unknown step"), "%s", r.log.data);
    e2e_free(&r);
    // A failed expectation names the key and its value, then dumps the state.
    e2e_run_ex(repo, "wait:idle\nexpect:branch=nope", &r, 2, 30000);
    CHECKF(strstr(r.log.data, "expectation failed: branch is \"main\""), "%s", r.log.data);
    CHECKF(strstr(r.log.data, "[script] state: {"), "%s", r.log.data);
    e2e_free(&r);
    // A click that never finds its item ends in the timeout.
    e2e_run_ex(repo, "wait:idle\nclick:No such button", &r, 3, 4000);
    CHECKF(strstr(r.log.data, "timeout in step 2") && strstr(r.log.data, "no item \"No such button\""), "%s", r.log.data);
    e2e_free(&r);
}
