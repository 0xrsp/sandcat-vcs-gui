#include "cli/cli.h"
#include "gh/gh.h"
#include "gh/repos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// "owner/name" -> owner, name (validated later by the gh layer).
static bool split_repo(const char* s, char* owner, u32 ocap, char* name, u32 ncap) {
    const char* slash = s ? strchr(s, '/') : nullptr;
    if (!slash || (u32)(slash - s) >= ocap || strlen(slash + 1) >= ncap) return false;
    memcpy(owner, s, (size_t)(slash - s));
    owner[slash - s] = 0;
    strcpy_s(name, ncap, slash + 1);
    return owner[0] && name[0];
}

static void print_ref(const char* label, const GhRepoRef* r) {
    printf("%-15s %s\n", label, r->full_name);
    printf("  owner/name    %s / %s\n  default       %s\n  clone         %s\n  ssh           %s\n  web           %s\n",
           r->owner, r->name, r->default_branch, r->clone_url, r->ssh_url, r->html_url);
}

static void print_info(const GhRepoInfo* i) {
    print_ref("repository", &i->repo);
    printf("  visibility    %s%s%s\n  permissions   %s%s%s\n  description   %s\n", i->visibility,
           i->fork ? " fork" : "", i->archived ? " archived" : "", i->perm_admin ? "admin " : "",
           i->perm_push ? "push " : "", i->perm_pull ? "pull" : "", i->description);
    if (i->has_parent) print_ref("parent", &i->parent);
}

CLI_CMD(cmd_gh_repos, "gh-repos", "[--limit N] [--host H]", "The user's repositories (clone list), most recently pushed first") {
    if (!cli_need_tools(true)) return 1;
    const char* lim = cli_value(argc, argv, "--limit");
    const u32 limit = lim ? (u32)strtoul(lim, nullptr, 10) : 0;
    GhRepoList l;
    Err err;
    if (!gh_repos_list(cli_value(argc, argv, "--host"), limit, nullptr, &l, &err)) return cli_fail("%s", err.msg);
    for (u32 i = 0; i < l.repos.count; ++i) {
        const GhRepo* r = &l.repos.data[i];
        printf("%-40s %-8s %s%s%s %s\n", gh_repo_str(&l, r->full_name), r->is_private ? "private" : "public",
               gh_repo_str(&l, r->default_branch), r->fork ? " fork" : "", r->archived ? " archived" : "",
               gh_repo_str(&l, r->pushed_at));
    }
    printf("%u repositories\n", l.repos.count);
    gh_repo_list_free(&l);
    return 0;
}

CLI_CMD(cmd_gh_repo, "gh-repo", "<owner/name> [--host H]", "One repository: default branch, fork parent, permissions") {
    static const char* const valued[] = { "--host", nullptr };
    char owner[128], name[128];
    if (!split_repo(cli_positional(argc, argv, 0, valued), owner, sizeof(owner), name, sizeof(name)))
        return cli_fail("usage: gh-repo <owner/name>");
    if (!cli_need_tools(true)) return 1;
    GhRepoInfo info;
    Err err;
    if (!gh_repo_info(cli_value(argc, argv, "--host"), owner, name, nullptr, &info, &err)) return cli_fail("%s", err.msg);
    print_info(&info);
    return 0;
}

CLI_CMD(cmd_gh_orgs, "gh-orgs", "[--host H]", "The user's organizations") {
    if (!cli_need_tools(true)) return 1;
    GhOrgList l;
    Err err;
    if (!gh_orgs_list(cli_value(argc, argv, "--host"), nullptr, &l, &err)) return cli_fail("%s", err.msg);
    for (u32 i = 0; i < l.logins.count; ++i) printf("%s\n", gh_org_str(&l, l.logins.data[i]));
    printf("%u organizations\n", l.logins.count);
    gh_org_list_free(&l);
    return 0;
}

CLI_CMD(cmd_gh_create, "gh-create", "<name> [--org O] [--description D] [--private] [--host H] --yes",
        "Create an empty GitHub repository (does nothing without --yes)") {
    static const char* const valued[] = { "--org", "--description", "--host", nullptr };
    const char* name = cli_positional(argc, argv, 0, valued);
    if (!name) return cli_fail("usage: gh-create <name> [--org O] [--description D] [--private] --yes");
    const char* org = cli_value(argc, argv, "--org");
    const bool priv = cli_flag(argc, argv, "--private");
    if (!cli_flag(argc, argv, "--yes")) {
        printf("would create %s repository %s/%s; pass --yes to do it\n", priv ? "private" : "public",
               org ? org : "<you>", name);
        return 1;
    }
    if (!cli_need_tools(true)) return 1;
    GhRepoInfo info;
    Err err;
    if (!gh_repo_create(cli_value(argc, argv, "--host"), org, name, cli_value(argc, argv, "--description"), priv,
                        nullptr, &info, &err))
        return cli_fail("%s", err.msg);
    print_info(&info);
    return 0;
}

CLI_CMD(cmd_gh_fork, "gh-fork", "<owner/name> [--org O] [--host H] --yes",
        "Fork a repository and wait until the fork exists (does nothing without --yes)") {
    static const char* const valued[] = { "--org", "--host", nullptr };
    char owner[128], name[128];
    if (!split_repo(cli_positional(argc, argv, 0, valued), owner, sizeof(owner), name, sizeof(name)))
        return cli_fail("usage: gh-fork <owner/name> [--org O] --yes");
    const char* org = cli_value(argc, argv, "--org");
    if (!cli_flag(argc, argv, "--yes")) {
        printf("would fork %s/%s into %s; pass --yes to do it\n", owner, name, org ? org : "your account");
        return 1;
    }
    if (!cli_need_tools(true)) return 1;
    GhRepoInfo info;
    Err err;
    if (!gh_repo_fork(cli_value(argc, argv, "--host"), owner, name, org, 0, nullptr, &info, &err))
        return cli_fail("%s", err.msg);
    print_info(&info);
    return 0;
}
