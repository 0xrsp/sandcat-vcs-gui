// Navigation pane task bodies (app/nav_logic.h) on temp repositories: stash apply / pop / drop of a stash that isn't
// the newest, the sha guard, tag push to a local bare remote, which local branch a remote branch checks out as.
#include "test.h"
#include "app/nav_logic.h"
#include "git/refs.h"
#include "git/stash.h"
#include <stdio.h>
#include <string.h>

static void stash_two(const char* repo) {
    test_write(repo, "a.txt", "first\n");
    test_git(repo, "stash", "push", "-q", "-u", "-m", "first", nullptr);
    test_write(repo, "b.txt", "second\n");
    test_git(repo, "stash", "push", "-q", "-u", "-m", "second", nullptr);
}

static void stash_sha(const char* repo, u32 index, char* out, u32 cap) {
    char rev[32];
    snprintf(rev, sizeof(rev), "stash@{%u}", index);
    Vec<char> o = {};
    test_git_out(repo, &o, "rev-parse", rev, nullptr);
    snprintf(out, cap, "%s", o.data ? o.data : "");
    vec_free(&o);
}

TEST(test_nav_stash_ops, "nav logic: stash apply / pop / drop by index + sha guard") {
    char repo[1024];
    test_repo("nav-stash", true, repo, sizeof(repo));
    stash_two(repo);
    NavStashReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", repo);
    GitOpResult res;
    Err err = {};
    // Apply stash@{1} ("first"): a.txt back, both stashes kept.
    r.op = NAV_STASH_APPLY;
    r.index = 1;
    stash_sha(repo, 1, r.sha, sizeof(r.sha));
    CHECKF(nav_stash_run(&r, &res, &err), "apply: %s", err.msg);
    CHECK(test_exists(repo, "a.txt") && !test_exists(repo, "b.txt"));
    GitStashList l = {};
    CHECK(git_stash_list(repo, &l, &err) && l.entries.count == 2);
    git_stash_list_free(&l);
    test_git(repo, "clean", "-q", "-fd", nullptr);
    // A stale sha (the list changed) is refused.
    r.op = NAV_STASH_DROP;
    r.index = 0;
    CHECK(!nav_stash_run(&r, &res, &err));
    // Pop stash@{0} ("second").
    r.op = NAV_STASH_POP;
    r.index = 0;
    stash_sha(repo, 0, r.sha, sizeof(r.sha));
    CHECKF(nav_stash_run(&r, &res, &err), "pop: %s", err.msg);
    CHECK(test_exists(repo, "b.txt"));
    // Drop the remaining one.
    r.op = NAV_STASH_DROP;
    r.index = 0;
    stash_sha(repo, 0, r.sha, sizeof(r.sha));
    CHECKF(nav_stash_run(&r, &res, &err), "drop: %s", err.msg);
    CHECK(git_stash_list(repo, &l, &err) && l.entries.count == 0);
    git_stash_list_free(&l);
}

TEST(test_nav_tag_push, "nav logic: push a tag to a local remote") {
    char origin[1024], repo[1024];
    test_bare_repo("nav-tag-origin", origin, sizeof(origin));
    test_repo("nav-tag", true, repo, sizeof(repo));
    test_git(repo, "remote", "add", "origin", origin, nullptr);
    test_git(repo, "tag", "v1", nullptr);
    NavTagPushReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", repo);
    snprintf(r.remote, sizeof(r.remote), "origin");
    snprintf(r.name, sizeof(r.name), "v1");
    GitOpResult res;
    Err err = {};
    CHECKF(nav_tag_push(&r, nullptr, nullptr, nullptr, &res, &err), "push: %s", err.msg);
    Vec<char> o = {};
    test_git_out(origin, &o, "tag", "--list", nullptr);
    CHECKF(o.data && !strcmp(o.data, "v1"), "tags on origin: %s", o.data ? o.data : "");
    vec_free(&o);
    r.remote[0] = 0;
    CHECK(!nav_tag_push(&r, nullptr, nullptr, nullptr, &res, &err));
}

TEST(test_nav_local_for_remote, "nav logic: local branch of a remote branch") {
    char origin[1024], repo[1024];
    test_bare_repo("nav-local-origin", origin, sizeof(origin));
    test_repo("nav-local", true, repo, sizeof(repo));
    test_git(repo, "remote", "add", "origin", origin, nullptr);
    test_git(repo, "push", "-q", "-u", "origin", "main", nullptr);
    test_git(repo, "push", "-q", "origin", "main:other", "main:same", nullptr);
    test_git(repo, "branch", "same", nullptr);         // same name, not tracking
    test_git(repo, "fetch", "-q", "origin", nullptr);
    GitRefs refs = {};
    Err err = {};
    CHECK(git_branches(repo, &refs, &err));
    CHECK(!strcmp(nav_local_for_remote(&refs, "origin/main"), "main"));
    CHECK(!strcmp(nav_local_for_remote(&refs, "origin/same"), "same"));
    CHECK(!strcmp(nav_local_for_remote(&refs, "origin/other"), ""));
    git_refs_free(&refs);
}
