#include "cli/cli.h"
#include "gh/checks.h"
#include "gh/gh.h"
#include "gh/pulls.h"
#include "gh/remote_url.h"
#include <stdio.h>
#include <string.h>

static bool split_owner_name(const char* s, char* owner, u32 ocap, char* name, u32 ncap) {
    const char* slash = s ? strchr(s, '/') : nullptr;
    if (!slash || (u32)(slash - s) >= ocap || strlen(slash + 1) >= ncap) return false;
    memcpy(owner, s, (size_t)(slash - s));
    owner[slash - s] = 0;
    strcpy_s(name, ncap, slash + 1);
    return owner[0] && name[0];
}

CLI_CMD(cmd_gh_checks, "gh-checks", "<owner/name> <sha> [--host H]", "CI check runs + commit statuses of a commit") {
    static const char* const valued[] = { "--host", nullptr };
    char owner[128], name[128];
    const char* sha = cli_positional(argc, argv, 1, valued);
    if (!split_owner_name(cli_positional(argc, argv, 0, valued), owner, sizeof(owner), name, sizeof(name)) || !sha)
        return cli_fail("usage: gh-checks <owner/name> <sha>");
    if (!cli_need_tools(true)) return 1;
    GhChecks c;
    Err err;
    if (!gh_checks_get(cli_value(argc, argv, "--host"), owner, name, sha, nullptr, &c, &err)) return cli_fail("%s", err.msg);
    for (u32 i = 0; i < c.checks.count; ++i) {
        const GhCheck* k = &c.checks.data[i];
        printf("%-8s %-6s %-40s %-20s %s\n", gh_outcome_name(k->outcome), k->source == GH_CHECK_RUN ? "run" : "status",
               gh_checks_str(&c, k->name), gh_checks_str(&c, k->app), gh_checks_str(&c, k->url));
    }
    printf("aggregate %s: %u checks (%u failure, %u pending, %u success, %u neutral)\n", gh_outcome_name(c.aggregate),
           c.checks.count, c.n_failure, c.n_pending, c.n_success, c.n_neutral);
    gh_checks_free(&c);
    return 0;
}

CLI_CMD(cmd_gh_pr, "gh-pr", "<owner/name> <branch> [--head-owner X] [--base B] [--host H]",
        "The open pull request of a branch (and the create-PR compare URL)") {
    static const char* const valued[] = { "--head-owner", "--base", "--host", nullptr };
    char owner[128], name[128];
    const char* branch = cli_positional(argc, argv, 1, valued);
    if (!split_owner_name(cli_positional(argc, argv, 0, valued), owner, sizeof(owner), name, sizeof(name)) || !branch)
        return cli_fail("usage: gh-pr <owner/name> <branch> [--head-owner X]");
    if (!cli_need_tools(true)) return 1;
    const char* host = cli_value(argc, argv, "--host");
    const char* head_owner = cli_value(argc, argv, "--head-owner");
    GhPull p;
    Err err;
    if (!gh_pull_for_branch(host, owner, name, head_owner, branch, nullptr, &p, &err)) return cli_fail("%s", err.msg);
    if (p.found)
        printf("#%llu %s%s\n  %s\n  %s:%s -> %s:%s\n", (unsigned long long)p.number, p.title, p.draft ? " (draft)" : "",
               p.html_url, p.head_owner, p.head_ref, p.base_owner, p.base_ref);
    else
        printf("no open pull request for %s:%s\n", head_owner ? head_owner : owner, branch);
    const char* base = cli_value(argc, argv, "--base");
    char url[2048];
    if (base && gh_url_compare(host, owner, name, base, head_owner ? head_owner : owner, branch, url, sizeof(url)))
        printf("create: %s\n", url);
    return 0;
}
