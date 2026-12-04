#include "test.h"
#include "git/git.h"
#include "git/tag.h"
#include <stdio.h>
#include <string.h>

namespace {

bool out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
            const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    got '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

} // namespace

TEST(test_tag_local, "tag create lightweight / annotated / force / delete") {
    char dir[1024];
    test_repo("tl", true, dir, sizeof(dir));
    test_write(dir, "a.txt", "a\n");
    test_git(dir, "add", "a.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "second", nullptr);
    GitTagOpts o = {};
    o.name = "light";
    GitOpResult res;
    Err err = {};
    CHECKF(git_tag_create(dir, &o, &res, &err), "light: %s", err.msg);
    CHECK(out_is(dir, "commit", "cat-file", "-t", "light"));
    o.name = "v1.0";
    o.rev = "HEAD~1";
    o.message = "Release 1.0\n\nWith a body line.\n";
    CHECKF(git_tag_create(dir, &o, &res, &err), "annotated: %s", err.msg);
    CHECK(out_is(dir, "tag", "cat-file", "-t", "v1.0"));
    CHECK(out_is(dir, "Release 1.0\n\nWith a body line.", "tag", "-l", "--format=%(contents)", "v1.0"));
    CHECK(out_is(dir, "Initial commit", "log", "-1", "--format=%s", "v1.0"));
    CHECK(!git_tag_create(dir, &o, &res, &err));
    CHECKF(res.fail == GF_EXISTS, "fail %s: %s", git_fail_name(res.fail), err.msg);
    o.force = true;
    o.rev = nullptr;
    CHECK(git_tag_create(dir, &o, &res, &err));
    CHECK(out_is(dir, "second", "log", "-1", "--format=%s", "v1.0"));
    CHECK(git_tag_delete(dir, "light", &res, &err));
    CHECK(out_is(dir, "v1.0", "tag", "-l"));
    CHECK(!git_tag_delete(dir, "light", &res, &err));
    o.name = "-bad";
    CHECK(!git_tag_create(dir, &o, &res, &err));
}

TEST(test_tag_remote, "tag push / delete remote") {
    char bare[1024], dir[1024];
    test_bare_repo("tr_origin", bare, sizeof(bare));
    test_repo("tr", true, dir, sizeof(dir));
    test_git(dir, "remote", "add", "origin", bare, nullptr);
    test_git(dir, "push", "-q", "origin", "main", nullptr);
    GitTagOpts o = {};
    o.name = "v1";
    o.message = "one";
    GitOpResult res;
    Err err = {};
    CHECK(git_tag_create(dir, &o, &res, &err));
    CHECKF(git_tag_push(dir, "origin", "v1", nullptr, &res, &err), "push: %s", err.msg);
    CHECK(res.outcome == GO_DONE && out_is(bare, "v1", "tag", "-l"));
    CHECK(git_tag_push(dir, "origin", "v1", nullptr, &res, &err) && res.outcome == GO_UP_TO_DATE);
    // Remote tag points elsewhere -> rejected.
    test_write(dir, "b.txt", "b\n");
    test_git(dir, "add", "b.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "b", nullptr);
    o.force = true;
    o.message = nullptr;
    CHECK(git_tag_create(dir, &o, &res, &err));
    CHECK(!git_tag_push(dir, "origin", "v1", nullptr, &res, &err));
    CHECKF(res.fail == GF_REJECTED, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECKF(git_tag_delete_remote(dir, "origin", "v1", nullptr, &res, &err), "delete remote: %s", err.msg);
    CHECK(out_is(bare, "", "tag", "-l"));
    CHECK(git_tag_delete_remote(dir, "origin", "v1", nullptr, &res, &err));     // already gone: git only warns
}
