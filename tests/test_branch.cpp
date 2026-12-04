#include "test.h"
#include "git/branch.h"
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

bool out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
            const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    got '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

bool file_is(const char* dir, const char* rel, const char* want) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && strcmp(v.data, want) == 0;
    vec_free(&v);
    return ok;
}

} // namespace

TEST(test_branch_create_rename_delete, "branch create / rename / delete") {
    char dir[1024];
    test_repo("bcrd", true, dir, sizeof(dir));
    GitOpResult res;
    Err err = {};
    CHECKF(git_branch_create(dir, "feature", nullptr, false, &res, &err), "create: %s", err.msg);
    CHECK(out_is(dir, "main", "branch", "--show-current"));
    CHECK(!git_branch_create(dir, "feature", nullptr, false, &res, &err));
    CHECKF(res.fail == GF_EXISTS, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(!git_branch_create(dir, "--force", nullptr, false, &res, &err));
    CHECK(!git_branch_create(dir, "bad..name", nullptr, false, &res, &err));
    // From a ref + checkout.
    commit_file(dir, "a.txt", "a\n", "second");
    CHECK(git_branch_create(dir, "old", "HEAD~1", true, &res, &err));
    CHECK(out_is(dir, "old", "branch", "--show-current"));
    CHECK(!test_exists(dir, "a.txt"));
    CHECK(git_branch_rename(dir, "old", "older", &res, &err));
    CHECK(out_is(dir, "older", "branch", "--show-current"));
    CHECK(!git_branch_rename(dir, "older", "main", &res, &err) && res.fail == GF_EXISTS);
    // Not fully merged: older gets a commit main doesn't have.
    commit_file(dir, "b.txt", "b\n", "only on older");
    test_git(dir, "switch", "-q", "main", nullptr);
    CHECK(!git_branch_delete(dir, "older", false, &res, &err));
    CHECKF(res.fail == GF_NOT_FULLY_MERGED, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(git_branch_delete(dir, "older", true, &res, &err));
    CHECK(git_branch_delete(dir, "feature", false, &res, &err));
    CHECK(out_is(dir, "main", "branch", "--format=%(refname:short)"));
    CHECK(!git_branch_delete(dir, "feature", false, &res, &err));
}

TEST(test_branch_switch_kinds, "branch switch: branch / detach / track remote") {
    char bare[1024], seed[1024], dir[1024];
    test_bare_repo("bsk_origin", bare, sizeof(bare));
    test_repo("bsk_seed", true, seed, sizeof(seed));
    test_git(seed, "switch", "-q", "-c", "topic", nullptr);
    commit_file(seed, "t.txt", "topic\n", "topic commit");
    test_git(seed, "push", "-q", bare, "main", "topic", nullptr);
    test_dir("bsk_clone", dir, sizeof(dir));
    test_git(dir, "clone", "-q", bare, ".", nullptr);

    GitSwitchOpts so = {};
    so.target = "origin/topic";
    so.kind = GSW_TRACK;
    GitOpResult res;
    Err err = {};
    CHECKF(git_switch(dir, &so, &res, &err), "track: %s", err.msg);
    CHECK(out_is(dir, "topic", "branch", "--show-current"));
    CHECK(out_is(dir, "origin/topic", "rev-parse", "--abbrev-ref", "topic@{u}"));
    CHECK(test_exists(dir, "t.txt"));
    // Again: the branch exists now.
    so.target = "main";
    so.kind = GSW_BRANCH;
    CHECK(git_switch(dir, &so, &res, &err) && res.outcome == GO_DONE);
    so.target = "origin/topic";
    so.kind = GSW_TRACK;
    CHECK(!git_switch(dir, &so, &res, &err) && res.fail == GF_EXISTS);
    so.new_name = "topic2";
    CHECK(git_switch(dir, &so, &res, &err));
    CHECK(out_is(dir, "topic2", "branch", "--show-current"));
    // Detach to a commit.
    so = {};
    so.target = "HEAD~1";
    so.kind = GSW_DETACH;
    CHECK(git_switch(dir, &so, &res, &err));
    CHECK(out_is(dir, "", "branch", "--show-current"));
    CHECK(!test_exists(dir, "t.txt"));
    // No guessing: a name that only exists remotely is not a local branch.
    test_git(dir, "branch", "-q", "-D", "topic", nullptr);
    so.target = "topic";
    so.kind = GSW_BRANCH;
    CHECK(!git_switch(dir, &so, &res, &err));
}

TEST(test_branch_switch_dirty, "branch switch with changes: refuse / leave / bring") {
    char dir[1024];
    test_repo("bsd", true, dir, sizeof(dir));
    commit_file(dir, "shared.txt", "base\n", "shared");
    test_git(dir, "branch", "other", nullptr);
    // Uncommitted: a modified tracked file + an untracked file.
    test_write(dir, "README.md", "# changed on main\n");
    test_write(dir, "new.txt", "untracked\n");

    GitSwitchOpts so = {};
    so.target = "other";
    so.dirty = GDM_REFUSE;
    GitOpResult res;
    Err err = {};
    CHECK(!git_switch(dir, &so, &res, &err));
    CHECK(res.fail == GF_DIRTY);
    CHECK(out_is(dir, "main", "branch", "--show-current"));
    CHECK(file_is(dir, "README.md", "# changed on main\n"));

    // Bring along: no collision -> carried over.
    so.dirty = GDM_BRING;
    CHECKF(git_switch(dir, &so, &res, &err), "bring: %s", err.msg);
    CHECK(out_is(dir, "other", "branch", "--show-current"));
    CHECK(file_is(dir, "README.md", "# changed on main\n") && test_exists(dir, "new.txt"));

    // Leave on the current branch ("other"): stashed with our marker, then switched to main clean.
    so.target = "main";
    so.dirty = GDM_LEAVE;
    CHECKF(git_switch(dir, &so, &res, &err), "leave: %s", err.msg);
    CHECK(res.outcome == GO_STASHED);
    CHECK(out_is(dir, "main", "branch", "--show-current"));
    CHECK(file_is(dir, "README.md", "# test\n") && !test_exists(dir, "new.txt"));
    CHECK(!git_worktree_dirty(dir));
    GitStashList sl;
    CHECK(git_stash_list(dir, &sl, &err));
    CHECK(sl.entries.count == 1);
    CHECK(git_stash_find_ours(&sl, "other") == 0 && git_stash_find_ours(&sl, "main") == -1);
    git_stash_list_free(&sl);
    // Leave with nothing to stash: plain switch.
    so.target = "other";
    CHECK(git_switch(dir, &so, &res, &err) && res.outcome == GO_DONE);

    // Bring along with a collision: other changes shared.txt, main has a local edit of it.
    commit_file(dir, "shared.txt", "changed on other\n", "other edit");
    test_git(dir, "switch", "-q", "main", nullptr);
    test_write(dir, "shared.txt", "local edit\n");
    so.target = "other";
    so.dirty = GDM_BRING;
    CHECK(!git_switch(dir, &so, &res, &err));
    CHECKF(res.fail == GF_LOCAL_CHANGES, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(out_is(dir, "main", "branch", "--show-current") && file_is(dir, "shared.txt", "local edit\n"));
    // Leave mode when the switch itself fails afterwards: the stash is restored.
    so.target = "no-such-branch";
    so.dirty = GDM_LEAVE;
    CHECK(!git_switch(dir, &so, &res, &err));
    CHECK(file_is(dir, "shared.txt", "local edit\n"));
    CHECK(git_stash_list(dir, &sl, &err) && sl.entries.count == 1);   // only the earlier "other" stash
    git_stash_list_free(&sl);
}

TEST(test_branch_delete_remote, "branch delete remote branch") {
    char bare[1024], dir[1024];
    test_bare_repo("bdr_origin", bare, sizeof(bare));
    test_repo("bdr", true, dir, sizeof(dir));
    test_git(dir, "remote", "add", "origin", bare, nullptr);
    test_git(dir, "push", "-q", "origin", "main", "main:gone", nullptr);
    test_git(dir, "fetch", "-q", "origin", nullptr);
    GitOpResult res;
    Err err = {};
    CHECKF(git_branch_delete_remote(dir, "origin", "gone", nullptr, &res, &err), "delete remote: %s", err.msg);
    CHECK(out_is(bare, "main", "branch", "--format=%(refname:short)"));
    CHECK(out_is(dir, "", "for-each-ref", "refs/remotes/origin/gone"));
    // Deleting a ref the remote doesn't have succeeds (git only warns).
    CHECK(git_branch_delete_remote(dir, "origin", "gone", nullptr, &res, &err));
    CHECK(!git_branch_delete_remote(dir, "nosuchremote", "gone", nullptr, &res, &err));
}
