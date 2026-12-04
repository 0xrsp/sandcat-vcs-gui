#include "test.h"
#include "git/git.h"
#include "git/stash.h"
#include <stdio.h>
#include <string.h>

namespace {

void commit_file(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

bool file_is(const char* dir, const char* rel, const char* want) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && strcmp(v.data, want) == 0;
    if (!ok) fprintf(stderr, "    %s = '%s', want '%s'\n", rel, v.data ? v.data : "(missing)", want);
    vec_free(&v);
    return ok;
}

u32 stash_count(const char* dir) {
    GitStashList l;
    Err err = {};
    const u32 n = git_stash_list(dir, &l, &err) ? l.entries.count : 0xFFFFFFFFu;
    git_stash_list_free(&l);
    return n;
}

} // namespace

TEST(test_stash_push_list_show, "stash push / list / files incl. untracked + our marker") {
    char dir[1024];
    test_repo("sp", true, dir, sizeof(dir));
    commit_file(dir, "old.txt", "a file to be renamed with enough content\nline 2\nline 3\n", "old");
    GitStashList l;
    Err err = {};
    CHECK(git_stash_list(dir, &l, &err) && l.entries.count == 0);
    git_stash_list_free(&l);

    GitStashPushOpts o = {};
    GitOpResult res;
    CHECK(git_stash_push(dir, &o, &res, &err) && res.outcome == GO_NOTHING);

    test_write(dir, "README.md", "# changed\n");
    test_write(dir, "new dir/untracked ü.txt", "untracked\n");
    test_git(dir, "mv", "old.txt", "renamed.txt", nullptr);
    o.include_untracked = true;
    o.message = "!!lw-ghmain";
    CHECKF(git_stash_push(dir, &o, &res, &err), "push: %s", err.msg);
    CHECK(res.outcome == GO_DONE);
    CHECK(!test_exists(dir, "new dir\\untracked ü.txt") && file_is(dir, "README.md", "# test\n"));

    test_git(dir, "switch", "-q", "-c", "feature", nullptr);
    test_write(dir, "README.md", "# feature wip\n");
    o = {};
    CHECK(git_stash_push(dir, &o, &res, &err) && res.outcome == GO_DONE);

    CHECK(git_stash_list(dir, &l, &err));
    CHECK(l.entries.count == 2);
    if (l.entries.count == 2) {
        const GitStashEntry& e0 = l.entries.data[0];
        const GitStashEntry& e1 = l.entries.data[1];
        CHECK(e0.index == 0 && e1.index == 1);
        CHECK(!e0.ours && strcmp(git_stash_str(&l, e0.branch), "feature") == 0);
        CHECKF(strstr(git_stash_str(&l, e0.message), "old") != nullptr, "msg %s", git_stash_str(&l, e0.message));
        CHECK(e1.ours && strcmp(git_stash_str(&l, e1.our_branch), "main") == 0);
        CHECK(strcmp(git_stash_str(&l, e1.branch), "main") == 0);
        CHECK(strcmp(git_stash_str(&l, e1.message), "!!lw-ghmain") == 0);
        CHECK(strlen(git_stash_str(&l, e1.sha)) == 40 && e1.time == 1767225600);
        CHECK(git_stash_find_ours(&l, "main") == 1 && git_stash_find_ours(&l, "feature") == -1);
    }
    git_stash_list_free(&l);

    GitStashFiles f;
    CHECKF(git_stash_files(dir, 1, &f, &err), "files: %s", err.msg);
    CHECK(f.untracked_sha[0] != 0);
    bool readme = false, renamed = false, untracked = false;
    for (u32 i = 0; i < f.files.count; ++i) {
        const GitStashFile& sf = f.files.data[i];
        const char* p = git_stash_files_str(&f, sf.path);
        if (!strcmp(p, "README.md")) readme = sf.status == 'M' && !sf.untracked;
        if (!strcmp(p, "renamed.txt")) renamed = sf.status == 'R' && !strcmp(git_stash_files_str(&f, sf.old_path), "old.txt");
        if (!strcmp(p, "new dir/untracked ü.txt")) untracked = sf.status == 'A' && sf.untracked;
    }
    CHECK(readme && renamed && untracked && f.files.count == 3);
    git_stash_files_free(&f);
    CHECK(git_stash_files(dir, 0, &f, &err) && f.untracked_sha[0] == 0 && f.files.count == 1);
    git_stash_files_free(&f);
    CHECK(!git_stash_files(dir, 5, &f, &err));
    git_stash_files_free(&f);
}

TEST(test_stash_apply_pop_drop, "stash apply / pop / drop / conflict / pathspec") {
    char dir[1024];
    test_repo("sap", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "a\n", "a");
    test_write(dir, "a.txt", "a changed\n");
    test_write(dir, "README.md", "# readme changed\n");
    // Only a.txt.
    GitStashPushOpts o = {};
    const char* paths[] = { "a.txt" };
    o.paths = paths;
    o.path_count = 1;
    o.message = "only a";
    GitOpResult res;
    Err err = {};
    CHECKF(git_stash_push(dir, &o, &res, &err), "push paths: %s", err.msg);
    CHECK(file_is(dir, "a.txt", "a\n") && file_is(dir, "README.md", "# readme changed\n"));
    test_git(dir, "checkout", "--", "README.md", nullptr);

    // Apply keeps the entry; a wrong expected sha is refused.
    CHECK(!git_stash_apply(dir, 0, "0000000000000000000000000000000000000000", &res, &err));
    Vec<char> sha = {};
    test_git_out(dir, &sha, "rev-parse", "stash@{0}", nullptr);
    CHECKF(git_stash_apply(dir, 0, sha.data, &res, &err), "apply: %s", err.msg);
    CHECK(res.outcome == GO_DONE && file_is(dir, "a.txt", "a changed\n") && stash_count(dir) == 1);
    // Pop with local changes in the way.
    CHECK(!git_stash_pop(dir, 0, nullptr, &res, &err));
    CHECKF(res.fail == GF_LOCAL_CHANGES, "fail %s: %s", git_fail_name(res.fail), err.msg);
    test_git(dir, "checkout", "--", "a.txt", nullptr);
    CHECKF(git_stash_pop(dir, 0, sha.data, &res, &err), "pop: %s", err.msg);
    CHECK(file_is(dir, "a.txt", "a changed\n") && stash_count(dir) == 0);

    // Pop with a conflict: entry kept, conflict state.
    CHECK(git_stash_push(dir, &o, &res, &err));
    commit_file(dir, "a.txt", "a committed differently\n", "a2");
    CHECK(git_stash_pop(dir, 0, nullptr, &res, &err));
    CHECK(res.outcome == GO_CONFLICTS);
    CHECK(stash_count(dir) == 1);
    test_git(dir, "reset", "-q", "--hard", nullptr);
    CHECKF(git_stash_drop(dir, 0, nullptr, &res, &err), "drop: %s", err.msg);
    CHECK(stash_count(dir) == 0);
    CHECK(!git_stash_drop(dir, 0, nullptr, &res, &err));
    vec_free(&sha);
}
