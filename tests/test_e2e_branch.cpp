// End-to-end: branches and history operations through the real GUI (e2e.h): a new branch leaving the changes behind
// and coming back for them, a merge with a conflict resolved in the conflicts view, a revert from the History tab.
#include "e2e.h"
#include <string.h>

TEST(test_e2e_new_branch_leave, "e2e: new branch leaving changes, switch back + restore") {
    if (!e2e_gui_available("e2e new branch")) return;
    char repo[1024];
    e2e_repo("e2e-newbranch", true, repo, sizeof(repo));
    test_write(repo, "README.md", "# test\nwork in progress\n");
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "Ctrl+Shift+N\n"
            "until:dialog=Create a branch\n"
            "click:##name\n"
            "type:feature\n"
            "click:Leave them on main\n"
            "click:Create branch\n"
            "wait:idle\n"
            "expect:branch=feature\n"
            "expect:changes=0\n"
            "Ctrl+B\n"                          // the navigation filter on BRANCHES
            "wait:150\n"
            "type:main\n"
            "until:nav_filter=main\n"
            "Enter\n"                           // switches to the first match
            "wait:idle\n"
            "expect:branch=main\n"
            "expect:our_stash=true\n"
            "click:Restore\n"
            "wait:idle\n"
            "expect:changes=1\n"
            "expect:our_stash=false",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "branch", "--show-current"), "main"));
    CHECKF(!strcmp(e2e_git(repo, &out, "status", "--porcelain"), " M README.md"), "status: %s", out.data);
    CHECK(!strcmp(e2e_git(repo, &out, "stash", "list"), ""));
    CHECK(!strcmp(e2e_git(repo, &out, "branch", "--list", "feature"), "  feature"));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_new_branch_bring, "e2e: new branch bringing changes") {
    if (!e2e_gui_available("e2e new branch (bring)")) return;
    char repo[1024];
    e2e_repo("e2e-bring", true, repo, sizeof(repo));
    test_write(repo, "README.md", "# test\ncarried over\n");
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "act:cmd:New branch\n"
            "until:dialog=Create a branch\n"
            "click:##name\n"
            "type:carry\n"
            "click:Bring them to carry\n"
            "click:Create branch\n"
            "wait:idle\n"
            "expect:branch=carry\n"
            "expect:changes=1\n"
            "expect:stashes=0",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "branch", "--show-current"), "carry"));
    CHECK(!strcmp(e2e_git(repo, &out, "status", "--porcelain"), " M README.md"));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_merge_conflict, "e2e: merge with a conflict, use the branch's version, continue") {
    if (!e2e_gui_available("e2e merge conflict")) return;
    char repo[1024];
    e2e_repo("e2e-merge", false, repo, sizeof(repo));
    test_write(repo, "a.txt", "base\n");
    test_git(repo, "add", "a.txt", nullptr);
    test_git(repo, "commit", "-q", "-m", "Base", nullptr);
    test_git(repo, "switch", "-q", "-c", "feature", nullptr);
    test_write(repo, "a.txt", "feature side\n");
    test_git(repo, "commit", "-q", "-am", "Feature change", nullptr);
    test_git(repo, "switch", "-q", "main", nullptr);
    test_write(repo, "a.txt", "main side\n");
    test_git(repo, "commit", "-q", "-am", "Main change", nullptr);
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "Ctrl+Shift+M\n"
            "click:feature\n"                   // the branch list of the merge dialog
            "click:Merge feature into main\n"   // enabled once the commits are counted
            "wait:idle\n"
            "expect:op=merge\n"
            "expect:conflicted=1\n"
            "expect:conflicts_view=true\n"
            "click:Resolve\n"
            "click:Use the version from feature\n"
            "wait:idle\n"
            "expect:conflicted=0\n"
            "click:Continue merge\n"
            "wait:idle\n"
            "expect:op=none\n"
            "expect:changes=0",
            &r);
    Vec<char> out = {};
    const char* parents = e2e_git(repo, &out, "log", "-1", "--format=%P");
    CHECKF(strchr(parents, ' ') != nullptr, "HEAD should be a merge commit, parents: %s", parents);
    CHECK(!strcmp(e2e_git(repo, &out, "show", "HEAD:a.txt"), "feature side"));
    CHECK(!strcmp(e2e_git(repo, &out, "status", "--porcelain"), ""));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_revert_history, "e2e: revert a commit from History") {
    if (!e2e_gui_available("e2e revert")) return;
    char repo[1024];
    e2e_repo("e2e-revert", true, repo, sizeof(repo));
    test_write(repo, "b.txt", "to be reverted\n");
    test_git(repo, "add", "b.txt", nullptr);
    test_git(repo, "commit", "-q", "-m", "Add b", nullptr);
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "view:history,row:0,menu\n"
            "click:Revert changes in commit\n"
            "wait:idle\n"
            "expect:tab=history\n"
            "expect:changes=0",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "log", "-1", "--format=%s"), "Revert \"Add b\""));
    CHECK(!test_exists(repo, "b.txt"));
    CHECK(!strcmp(e2e_git(repo, &out, "rev-list", "--count", "HEAD"), "3"));
    vec_free(&out);
    e2e_free(&r);
}
