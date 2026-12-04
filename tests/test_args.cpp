// Argument hygiene across the write operations: names git would read as options and names too long for the refspec
// buffers are refused before git runs (a cut refspec would name another ref).
#include "test.h"
#include "git/branch.h"
#include "git/merge.h"
#include "git/remote.h"
#include "git/tag.h"
#include <string.h>

TEST(test_args_refused, "args: option-like and over-long ref names are refused") {
    char dir[1024];
    test_repo("args_refused", true, dir, sizeof(dir));
    char longname[1300];
    memset(longname, 'n', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = 0;
    GitOpResult res;
    Err err = {};
    // Over-long: refspec / ref buffers.
    CHECK(!git_tag_push(dir, "origin", longname, nullptr, &res, &err) && res.fail == GF_ERROR && strstr(err.msg, "invalid"));
    CHECK(!git_tag_delete_remote(dir, "origin", longname, nullptr, &res, &err) && strstr(err.msg, "invalid"));
    CHECK(!git_branch_delete_remote(dir, "origin", longname, nullptr, &res, &err) && strstr(err.msg, "invalid"));
    CHECK(!git_merge_update_from_default(dir, "origin", longname, &res, &err) && strstr(err.msg, "invalid"));
    GitPushOpts p = {};
    p.remote = "origin";
    p.branch = "main";
    p.remote_branch = longname;
    CHECK(!git_push(dir, &p, nullptr, &res, &err) && strstr(err.msg, "invalid"));
    p.remote_branch = "main";
    p.force_with_lease = true;
    p.lease_sha = longname;
    CHECK(!git_push(dir, &p, nullptr, &res, &err) && strstr(err.msg, "invalid"));
    // Option-like names.
    CHECK(!git_branch_create(dir, "--orphan", nullptr, false, &res, &err) && res.fail == GF_ERROR);
    CHECK(!git_tag_delete(dir, "-d", &res, &err));
    CHECK(!git_merge(dir, "--abort", &res, &err));
    CHECK(!git_reset(dir, GRESET_HARD, "--merge", &err));
    GitFetchOpts f = {};
    f.remote = "--upload-pack=x";
    CHECK(!git_fetch(dir, &f, nullptr, &res, &err));
    CHECK(!git_remote_add(dir, "x", "--upload-pack=y", &res, &err));
}
