// The GUI side of linked worktrees without ImGui: the navigation's task bodies and helpers (app/nav_logic.h: add /
// remove / lock, the branch checked out in another worktree, the default folder) and the repository list's grouping
// (app/toolbar_logic.h: worktrees under their main one, the shared git dir read from .git).
#include "test.h"
#include "app/nav_logic.h"
#include "app/toolbar_logic.h"
#include "git/refs.h"
#include "git/worktree.h"
#include <stdio.h>
#include <string.h>

static u32 wt_count(const char* repo) {
    GitWtList l = {};
    Err err = {};
    const u32 n = git_wt_list(repo, &l, &err) ? l.items.count : 0;
    git_wt_list_free(&l);
    return n;
}

TEST(test_nav_worktree_ops, "worktree ui: nav logic - add / remove / lock, branches checked out elsewhere") {
    char repo[1024], wt[1100], wt2[1100];
    test_repo("nav-wt", true, repo, sizeof(repo));
    test_git(repo, "branch", "topic", nullptr);
    snprintf(wt, sizeof(wt), "%s-topic", repo);
    snprintf(wt2, sizeof(wt2), "%s-spike", repo);
    NavWtReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", repo);
    r.op = NAV_WT_ADD;
    r.add_kind = GWA_BRANCH;
    snprintf(r.branch, sizeof(r.branch), "topic");
    snprintf(r.path, sizeof(r.path), "%s", wt);
    GitOpResult res;
    Err err = {};
    CHECKF(nav_wt_run(&r, &res, &err), "add: %s", err.msg);
    CHECK(wt_count(repo) == 2);

    // Seen from the main worktree, topic is checked out elsewhere and main isn't; from the linked one the other way.
    GitRefs refs = {};
    CHECKF(git_branches(repo, &refs, &err), "%s", err.msg);
    const u32 ti = git_refs_find(&refs, "topic", false), mi = git_refs_find(&refs, "main", false);
    CHECK(ti != ~0u && mi != ~0u);
    if (ti != ~0u && mi != ~0u) {
        const GitBranch* topic = &refs.branches.data[ti];
        const GitBranch* main = &refs.branches.data[mi];
        CHECK(git_wt_path_same(nav_branch_elsewhere(&refs, topic, repo), wt));
        CHECK(!nav_branch_elsewhere(&refs, main, repo)[0]);
        CHECK(!nav_branch_elsewhere(&refs, topic, wt)[0]);
        CHECK(git_wt_path_same(nav_branch_elsewhere(&refs, main, wt), repo));
        CHECK(!nav_branch_elsewhere(&refs, nullptr, repo)[0]);
    }
    git_refs_free(&refs);

    // The same branch in a second worktree is refused.
    snprintf(r.path, sizeof(r.path), "%s", wt2);
    CHECK(!nav_wt_run(&r, &res, &err) && res.fail == GF_IN_WORKTREE);
    // A new branch from main instead.
    r.add_kind = GWA_NEW_BRANCH;
    snprintf(r.branch, sizeof(r.branch), "spike");
    snprintf(r.start, sizeof(r.start), "main");
    CHECKF(nav_wt_run(&r, &res, &err), "add new branch: %s", err.msg);
    CHECK(wt_count(repo) == 3);

    // Lock / unlock.
    NavWtReq o = {};
    snprintf(o.repo, sizeof(o.repo), "%s", repo);
    snprintf(o.path, sizeof(o.path), "%s", wt2);
    o.op = NAV_WT_LOCK;
    CHECKF(nav_wt_run(&o, &res, &err), "lock: %s", err.msg);
    GitWtList l = {};
    CHECK(git_wt_list(repo, &l, &err));
    const i32 k = git_wt_find(&l, wt2);
    CHECK(k > 0 && l.items.data[k].locked);
    git_wt_list_free(&l);
    o.op = NAV_WT_REMOVE;
    CHECK(!nav_wt_run(&o, &res, &err));                         // locked: never removed
    o.op = NAV_WT_UNLOCK;
    CHECKF(nav_wt_run(&o, &res, &err), "unlock: %s", err.msg);

    // Remove: untracked files inside need force.
    test_write(wt2, "new.txt", "x\n");
    o.op = NAV_WT_REMOVE;
    CHECK(!nav_wt_run(&o, &res, &err) && res.fail == GF_LOCAL_CHANGES);
    CHECK(test_exists(wt2, "new.txt"));
    o.force = true;
    CHECKF(nav_wt_run(&o, &res, &err), "force remove: %s", err.msg);
    CHECK(!test_exists(wt2, "new.txt"));
    CHECK(wt_count(repo) == 2);

    // Prune is fine with nothing to prune.
    o.op = NAV_WT_PRUNE;
    CHECKF(nav_wt_run(&o, &res, &err), "prune: %s", err.msg);
    o.op = 99;
    CHECK(!nav_wt_run(&o, &res, &err));
}

TEST(test_nav_worktree_default_path, "worktree ui: default folder of a new worktree") {
    char out[1100];
    CHECK(nav_wt_default_path("C:/src/proj", "feature/x", out, sizeof(out)) && !strcmp(out, "C:\\src\\proj-feature-x"));
    CHECK(nav_wt_default_path("C:\\proj\\", "a:b*c", out, sizeof(out)) && !strcmp(out, "C:\\proj-a-b-c"));
    CHECK(nav_wt_default_path("\\\\srv\\share\\proj", "x", out, sizeof(out)) && !strcmp(out, "\\\\srv\\share\\proj-x"));
    CHECK(nav_wt_default_path("C:/proj", "", out, sizeof(out)) && !strcmp(out, "C:\\proj-worktree"));
    CHECK(nav_wt_default_path("C:/proj", nullptr, out, sizeof(out)) && !strcmp(out, "C:\\proj-worktree"));
    CHECK(nav_wt_default_path("C:/proj", "dots...", out, sizeof(out)) && !strcmp(out, "C:\\proj-dots"));
    CHECK(!nav_wt_default_path("C:\\", "x", out, sizeof(out)));         // no parent folder
    CHECK(!nav_wt_default_path("proj", "x", out, sizeof(out)));
    CHECK(!nav_wt_default_path("", "x", out, sizeof(out)));
    CHECK(!nav_wt_default_path(nullptr, "x", out, sizeof(out)));
    CHECK(!nav_wt_default_path("C:/proj", "x", out, 8));                 // doesn't fit
}

TEST(test_tb_repo_worktree_group, "worktree ui: repository list - linked worktrees under their main one") {
    // 0 = main of a, 1 / 3 = its linked worktrees, 2 = b, 4 = a worktree of c (not listed), 5 = unknown (missing).
    const char* common[] = { "C:/a/.git", "C:/a/.git", "C:/b/.git", "c:\\A\\.git\\", "C:/c/.git", "" };
    const bool linked[] = { false, true, false, true, true, false };
    const u32 in[] = { 1, 2, 4, 5, 0, 3 };
    u32 out[6] = {};
    u8 depth[6] = {};
    tb_repo_group_worktrees(common, linked, in, 6, out, depth);
    const u32 want[] = { 2, 4, 5, 0, 1, 3 };
    const u8 want_depth[] = { 0, 0, 0, 0, 1, 1 };
    for (u32 i = 0; i < 6; ++i) CHECKF(out[i] == want[i] && depth[i] == want_depth[i], "row %u: %u/%u", i, out[i], depth[i]);
    // A linked entry with an empty common dir is never grouped; nothing at all is fine.
    const char* c2[] = { "", "" };
    const bool l2[] = { false, true };
    const u32 in2[] = { 1, 0 };
    tb_repo_group_worktrees(c2, l2, in2, 2, out, depth);
    CHECK(out[0] == 1 && out[1] == 0 && !depth[0] && !depth[1]);
    tb_repo_group_worktrees(c2, l2, in2, 0, out, depth);
}

TEST(test_tb_repo_common_dir, "worktree ui: shared git dir of a listed folder from its .git entry") {
    char repo[1024], wt[1100], dir[1024], common[1100], common2[1100];
    test_repo("tb-common", true, repo, sizeof(repo));
    snprintf(wt, sizeof(wt), "%s-wt", repo);
    test_git(repo, "worktree", "add", "-q", "-b", "wt", wt, nullptr);
    bool linked = true;
    CHECK(tb_repo_common_dir(repo, common, sizeof(common), &linked) && !linked);
    CHECKF(strlen(common) > 5 && !_stricmp(common + strlen(common) - 5, "\\.git"), "%s", common);
    CHECK(tb_repo_common_dir(wt, common2, sizeof(common2), &linked) && linked);
    CHECKF(git_wt_path_same(common, common2), "%s vs %s", common, common2);
    // No .git, a .git file that isn't "gitdir: ...", a gitdir without commondir (submodule / separate git dir).
    test_dir("tb-common-none", dir, sizeof(dir));
    CHECK(!tb_repo_common_dir(dir, common, sizeof(common), &linked) && !linked);
    test_write(dir, ".git", "nonsense\n");
    CHECK(!tb_repo_common_dir(dir, common, sizeof(common), &linked));
    test_write(dir, ".git", "gitdir:\n");
    CHECK(!tb_repo_common_dir(dir, common, sizeof(common), &linked));
    test_write(dir, ".git", "gitdir: modules/sub\r\n");
    CHECK(tb_repo_common_dir(dir, common, sizeof(common), &linked) && !linked);
    CHECKF(strstr(common, "tb-common-none\\modules\\sub") != nullptr, "%s", common);
    char tiny[8];
    CHECK(!tb_repo_common_dir(repo, tiny, sizeof(tiny), &linked));
}
