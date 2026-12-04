// tag: create / delete / push / delete-remote.
#include "cli/cli.h"
#include "git/git.h"
#include "git/tag.h"
#include <stdio.h>
#include <string.h>

// Defined in cmd_remote.cpp.
void cli_git_net_init(GitNetOpts* net, int argc, char** argv, const char* repo, const char* remote_or_url);
void cli_git_progress_end();

static const char* const k_valued[] = { "--at", "--message", nullptr };

CLI_CMD(cmd_tag, "tag",
        "<repo> create <name> [--at <rev>] [--message <msg>] [--force] | delete <name> | push <remote> <name> | "
        "delete-remote <remote> <name> [--quiet] [--no-gh]",
        "Create (lightweight, or annotated with --message) / delete / push / delete a remote tag") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    const char* sub = cli_positional(argc, argv, 1, k_valued);
    const char* a = cli_positional(argc, argv, 2, k_valued);
    const char* b = cli_positional(argc, argv, 3, k_valued);
    if (!repo || !sub || !a) return cli_fail("usage: tag <repo> create|delete|push|delete-remote ...");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    bool ok;
    if (!strcmp(sub, "create")) {
        GitTagOpts o = {};
        o.name = a;
        o.rev = cli_value(argc, argv, "--at");
        o.message = cli_value(argc, argv, "--message");
        o.force = cli_flag(argc, argv, "--force");
        ok = git_tag_create(repo, &o, &res, &err);
    } else if (!strcmp(sub, "delete")) {
        ok = git_tag_delete(repo, a, &res, &err);
    } else if ((!strcmp(sub, "push") || !strcmp(sub, "delete-remote")) && b) {
        GitNetOpts net;
        cli_git_net_init(&net, argc, argv, repo, a);
        ok = sub[0] == 'p' ? git_tag_push(repo, a, b, &net, &res, &err) : git_tag_delete_remote(repo, a, b, &net, &res, &err);
        cli_git_progress_end();
    } else {
        return cli_fail("usage: tag <repo> create <name> [...] | delete <name> | push <remote> <name> | delete-remote <remote> <name>");
    }
    if (!ok) return cli_fail("tag %s failed [%s]: %s", sub, git_fail_name(res.fail), err.msg);
    printf("tag %s: %s\n", sub, git_outcome_name(res.outcome));
    return 0;
}
