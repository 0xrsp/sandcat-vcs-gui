// worktree: list / add / remove / prune / lock / unlock / move (linked worktrees, git/worktree.h).
#include "cli/cli.h"
#include "git/git.h"
#include "git/progress.h"
#include "git/worktree.h"
#include <stdio.h>
#include <string.h>

static const char* const k_valued[] = { "--new", nullptr };

static int wt_list(const char* repo) {
    GitWtList l;
    Err err = {};
    if (!git_wt_list(repo, &l, &err)) {
        git_wt_list_free(&l);
        return cli_fail("worktree list failed: %s", err.msg);
    }
    for (u32 i = 0; i < l.items.count; ++i) {
        const GitWt& w = l.items.data[i];
        printf("%s  ", git_wt_str(&l, w.path));
        if (w.bare) printf("(bare)");
        else if (w.detached || !w.branch) printf("(detached %.7s)", git_wt_str(&l, w.head));
        else printf("%s", git_wt_str(&l, w.branch));
        if (w.is_main) printf("  [main worktree]");
        if (w.locked) printf("  locked%s%s", w.lock_reason ? ": " : "", git_wt_str(&l, w.lock_reason));
        if (w.prunable) printf("  prunable%s%s", w.prune_reason ? ": " : "", git_wt_str(&l, w.prune_reason));
        printf("\n");
    }
    git_wt_list_free(&l);
    return 0;
}

CLI_CMD(cmd_worktree, "worktree",
        "<repo> [list] | add <path> (<branch> | --new <branch> [<start>] | --detach [<start>]) | remove <path> [--force] | "
        "prune | lock <path> [<reason>] | unlock <path> | move <from> <to>",
        "Linked worktrees: list / add (existing branch, --new branch from <start>, --detach at <start>) / remove / "
        "prune / lock / unlock / move") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    const char* sub = cli_positional(argc, argv, 1, k_valued);
    const char* a = cli_positional(argc, argv, 2, k_valued);
    const char* b = cli_positional(argc, argv, 3, k_valued);
    if (!repo) return cli_fail("usage: worktree <repo> list|add|remove|prune|lock|unlock|move ...");
    if (!sub) sub = "list";
    if (!cli_need_tools(false)) return 1;
    if (!strcmp(sub, "list")) return wt_list(repo);
    GitOpResult res = {};
    Err err = {};
    bool ok;
    if (!strcmp(sub, "add") && a) {
        GitWtAddOpts o = {};
        o.path = a;
        const char* nb = cli_value(argc, argv, "--new");
        if (nb) {
            o.kind = GWA_NEW_BRANCH;
            o.branch = nb;
            o.start = b;
        } else if (cli_flag(argc, argv, "--detach")) {
            o.kind = GWA_DETACH;
            o.start = b;
        } else {
            if (!b) return cli_fail("usage: worktree <repo> add <path> <branch> | --new <branch> [<start>] | --detach [<start>]");
            o.kind = GWA_BRANCH;
            o.branch = b;
        }
        ok = git_wt_add(repo, &o, &res, &err);
    } else if (!strcmp(sub, "remove") && a) {
        ok = git_wt_remove(repo, a, cli_flag(argc, argv, "--force"), &res, &err);
    } else if (!strcmp(sub, "prune")) {
        ok = git_wt_prune(repo, &res, &err);
    } else if (!strcmp(sub, "lock") && a) {
        ok = git_wt_lock(repo, a, b, &res, &err);
    } else if (!strcmp(sub, "unlock") && a) {
        ok = git_wt_unlock(repo, a, &res, &err);
    } else if (!strcmp(sub, "move") && a && b) {
        ok = git_wt_move(repo, a, b, &res, &err);
    } else {
        return cli_fail("usage: worktree <repo> list | add <path> ... | remove <path> | prune | lock <path> [<reason>] | "
                        "unlock <path> | move <from> <to>");
    }
    if (!ok) return cli_fail("worktree %s failed [%s]: %s", sub, git_fail_name(res.fail), err.msg);
    printf("worktree %s: %s\n", sub, git_outcome_name(res.outcome));
    return 0;
}
