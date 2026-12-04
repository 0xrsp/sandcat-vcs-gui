// git_recycle_paths_ex: Recycle Bin moves that report (and keep) files the shell would delete permanently.
#include "test.h"
#include "app/changes_logic.h"
#include "git/index.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

TEST(test_recycle_ex_basic, "recycle ex: files go to the Recycle Bin, missing skipped, bad paths refused") {
    char dir[1024];
    test_dir("rcx", dir, sizeof(dir));
    test_write(dir, "a.txt", "a\n");
    test_write(dir, "sub/b c.txt", "b\n");
    const char* paths[] = { "a.txt", "missing.txt", "sub/b c.txt" };
    Vec<u32> refused = {};
    Err err = {};
    CHECKF(git_recycle_paths_ex(dir, paths, 3, nullptr, &refused, &err), "recycle: %s", err.msg);
    CHECKF(refused.count == 0, "%u refused", refused.count);
    CHECK(!test_exists(dir, "a.txt") && !test_exists(dir, "sub/b c.txt"));
    const char* bad[] = { "../outside.txt" };
    CHECK(!git_recycle_paths_ex(dir, bad, 1, nullptr, &refused, &err));
    CHECK(git_recycle_paths_ex(dir, nullptr, 0, nullptr, &refused, &err) && refused.count == 0);
    // The old entry point still works.
    test_write(dir, "c.txt", "c\n");
    const char* one[] = { "c.txt" };
    CHECK(git_recycle_paths(dir, one, 1, &err) && !test_exists(dir, "c.txt"));
    vec_free(&refused);
}

// A UNC path (the administrative share of the test directory's drive) has no Recycle Bin: the file must be reported
// and stay. Skipped when the share isn't reachable (needs admin shares enabled for this account).
TEST(test_recycle_ex_unc, "recycle ex: no Recycle Bin (UNC) -> reported, file kept") {
    char dir[1024];
    test_dir("rcu", dir, sizeof(dir));
    char full[1024];
    if (!GetFullPathNameA(dir, sizeof(full), full, nullptr) || full[1] != ':') return;
    char unc[1100];
    snprintf(unc, sizeof(unc), "\\\\localhost\\%c$%s", full[0], full + 2);
    if (GetFileAttributesA(unc) == INVALID_FILE_ATTRIBUTES) {
        printf("    (skipped: %s not reachable)\n", unc);
        return;
    }
    test_write(dir, "keep.txt", "keep\n");
    const char* paths[] = { "keep.txt" };
    Vec<u32> refused = {};
    Err err = {};
    CHECKF(git_recycle_paths_ex(unc, paths, 1, nullptr, &refused, &err), "recycle: %s", err.msg);
    CHECKF(refused.count == 1 && refused.data[0] == 0, "%u refused", refused.count);
    CHECK(test_exists(dir, "keep.txt"));
    vec_free(&refused);

    // The Changes discard task: stops and lists the file; with `permanent` (the user agreed) it is deleted.
    ChgDiscardReq* r = chg_discard_req(unc);
    chg_discard_add(r, "keep.txt", nullptr, DFS_UNTRACKED);
    CHECK(!chg_discard_run(r, &err));
    CHECK(r->not_recycled.count == 1 && r->not_recycled.data[0] == 0 && test_exists(dir, "keep.txt"));
    r->permanent = true;
    CHECKF(chg_discard_run(r, &err), "permanent: %s", err.msg);
    CHECK(!test_exists(dir, "keep.txt") && r->not_recycled.count == 0);
    chg_discard_req_free(r);
}
