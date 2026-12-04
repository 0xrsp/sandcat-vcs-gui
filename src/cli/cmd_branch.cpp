// Branch commands: checkout, branch-new, branch-rename, branch-delete.
#include "cli/cli.h"
#include "git/branch.h"
#include "git/git.h"
#include <stdio.h>
#include <string.h>

// Defined in cmd_remote.cpp.
void cli_git_net_init(GitNetOpts* net, int argc, char** argv, const char* repo, const char* remote_or_url);
void cli_git_progress_end();

static int branch_result(const char* what, bool ok, const GitOpResult& res, const Err& err) {
    cli_git_progress_end();
    if (!ok) {
        cli_fail("%s failed [%s]: %s", what, git_fail_name(res.fail), err.msg);
        if (res.fail == GF_DIRTY) fprintf(stderr, "hint: --leave stashes the changes on this branch, --bring takes them along\n");
        if (res.fail == GF_NOT_FULLY_MERGED) fprintf(stderr, "hint: --force deletes it anyway\n");
        return 1;
    }
    printf("%s: %s\n", what, git_outcome_name(res.outcome));
    return 0;
}

static const char* const k_valued[] = { "--as", "--from", "--remote", nullptr };

CLI_CMD(cmd_checkout, "checkout", "<repo> <branch|commit|remote/branch> [--detach | --track [--as <name>]] [--leave | --bring]",
        "Switch branches (uncommitted changes: refused unless --leave (stash for this branch) or --bring)") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    const char* target = cli_positional(argc, argv, 1, k_valued);
    if (!repo || !target) return cli_fail("usage: checkout <repo> <target> [--detach | --track [--as <name>]] [--leave | --bring]");
    if (!cli_need_tools(false)) return 1;
    GitSwitchOpts o = {};
    o.target = target;
    o.kind = cli_flag(argc, argv, "--detach") ? GSW_DETACH : cli_flag(argc, argv, "--track") ? GSW_TRACK : GSW_BRANCH;
    o.new_name = cli_value(argc, argv, "--as");
    o.dirty = cli_flag(argc, argv, "--leave") ? GDM_LEAVE : cli_flag(argc, argv, "--bring") ? GDM_BRING : GDM_REFUSE;
    GitOpResult res = {};
    Err err = {};
    const bool ok = git_switch(repo, &o, &res, &err);
    return branch_result("checkout", ok, res, err);
}

CLI_CMD(cmd_branch_new, "branch-new", "<repo> <name> [--from <rev>] [--checkout]", "Create a branch (optionally switch to it)") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    const char* name = cli_positional(argc, argv, 1, k_valued);
    if (!repo || !name) return cli_fail("usage: branch-new <repo> <name> [--from <rev>] [--checkout]");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const bool ok = git_branch_create(repo, name, cli_value(argc, argv, "--from"), cli_flag(argc, argv, "--checkout"), &res, &err);
    return branch_result("branch-new", ok, res, err);
}

CLI_CMD(cmd_branch_rename, "branch-rename", "<repo> <old> <new>", "Rename a local branch") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* from = cli_positional(argc, argv, 1);
    const char* to = cli_positional(argc, argv, 2);
    if (!repo || !from || !to) return cli_fail("usage: branch-rename <repo> <old> <new>");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const bool ok = git_branch_rename(repo, from, to, &res, &err);
    return branch_result("branch-rename", ok, res, err);
}

CLI_CMD(cmd_branch_delete, "branch-delete", "<repo> <name> [--force] | <repo> <name> --remote <remote> [--quiet] [--no-gh]",
        "Delete a local branch, or with --remote the branch on that remote") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    const char* name = cli_positional(argc, argv, 1, k_valued);
    if (!repo || !name) return cli_fail("usage: branch-delete <repo> <name> [--force] | --remote <remote>");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const char* remote = cli_value(argc, argv, "--remote");
    bool ok;
    if (remote) {
        GitNetOpts net;
        cli_git_net_init(&net, argc, argv, repo, remote);
        ok = git_branch_delete_remote(repo, remote, name, &net, &res, &err);
    } else {
        ok = git_branch_delete(repo, name, cli_flag(argc, argv, "--force"), &res, &err);
    }
    return branch_result("branch-delete", ok, res, err);
}
