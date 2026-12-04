// End-to-end: the navigation pane through the real GUI (e2e.h): switch a branch by double-click and by its context
// menu, check out a remote branch, show a stash in the right pane and pop it from its menu, check out a tag.
#include "e2e.h"
#include <stdio.h>
#include <string.h>

TEST(test_e2e_nav_branches, "e2e: navigation - switch by double-click / menu, remote checkout") {
    if (!e2e_gui_available("e2e nav branches")) return;
    char origin[1024], repo[1024];
    test_bare_repo("e2e-nav-origin", origin, sizeof(origin));
    e2e_repo("e2e-nav", true, repo, sizeof(repo));
    test_git(repo, "branch", "feature", nullptr);
    test_git(repo, "branch", "topic", nullptr);
    test_git(repo, "remote", "add", "origin", origin, nullptr);
    test_git(repo, "push", "-q", "origin", "main", "topic:remote-only", nullptr);
    test_git(repo, "fetch", "-q", "origin", nullptr);
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "act:nav.activate:branches/feature\n"       // double-click
            "wait:idle\n"
            "expect:branch=feature\n"
            "act:nav.menu:branches/topic\n"
            "click:Switch to this branch\n"
            "wait:idle\n"
            "expect:branch=topic\n"
            "act:nav.activate:remotes/origin/remote-only\n"     // no local branch yet: a tracking one is created
            "wait:idle\n"
            "expect:branch=remote-only\n"
            "expect:upstream=origin/remote-only",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "branch", "--show-current"), "remote-only"));
    CHECK(!strcmp(e2e_git(repo, &out, "rev-parse", "--abbrev-ref", "remote-only@{upstream}"), "origin/remote-only"));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_nav_panels, "e2e: navigation - repository and refs panels filter independently") {
    if (!e2e_gui_available("e2e nav panels")) return;
    char repo[1024];
    e2e_repo("e2e-nav-panels", true, repo, sizeof(repo));
    test_git(repo, "branch", "feature", nullptr);
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "Ctrl+T\n"                                  // the repositories panel's filter
            "wait:150\n"
            "type:zzz\n"
            "until:nav_repo_filter=zzz\n"
            "expect:nav_ref_filter!~z\n"
            "Ctrl+B\n"                                  // the refs panel's filter, limited to branches
            "wait:150\n"
            "type:feat\n"
            "until:nav_ref_filter=feat\n"
            "expect:nav_filter=feat\n"
            "expect:nav_repo_filter=zzz\n"              // the other panel keeps its filter
            "Enter\n"                                   // switches to the first match
            "wait:idle\n"
            "expect:branch=feature",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "branch", "--show-current"), "feature"));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_nav_stash_tag, "e2e: navigation - stash shown + popped, tag checked out") {
    if (!e2e_gui_available("e2e nav stash")) return;
    char repo[1024];
    e2e_repo("e2e-nav-stash", true, repo, sizeof(repo));
    test_git(repo, "tag", "v1", nullptr);
    test_write(repo, "c.txt", "second\n");
    test_git(repo, "add", "c.txt", nullptr);
    test_git(repo, "commit", "-q", "-m", "Second", nullptr);
    test_write(repo, "README.md", "# test\nstashed line\n");
    test_git(repo, "stash", "push", "-q", "-m", "spike", nullptr);
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "expect:stashes=1\n"
            "expect:changes=0\n"
            "act:nav.click:stashes/#0\n"
            "until:nav_stash=0\n"                       // the right pane shows stash@{0}
            "act:nav.menu:stashes/#0\n"
            "click:Pop (apply and drop)\n"
            "wait:idle\n"
            "expect:stashes=0\n"
            "expect:changes=1\n"
            "expect:nav_stash=-1\n"
            "act:nav.menu:tags/v1\n"
            "click:Check out (detached HEAD)...\n"
            "until:dialog~Check out tag\n"
            "click:Check out\n"
            "wait:idle\n"
            "expect:detached=true",
            &r);
    Vec<char> out = {};
    char tag[64];
    snprintf(tag, sizeof(tag), "%s", e2e_git(repo, &out, "rev-parse", "v1^{commit}"));
    CHECK(!strcmp(e2e_git(repo, &out, "rev-parse", "HEAD"), tag));
    CHECK(!strcmp(e2e_git(repo, &out, "stash", "list"), ""));
    CHECKF(strstr(e2e_git(repo, &out, "status", "--porcelain"), "README.md") != nullptr, "status: %s", out.data);
    vec_free(&out);
    e2e_free(&r);
}
