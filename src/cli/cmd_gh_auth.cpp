#include "cli/cli.h"
#include "gh/auth.h"
#include "gh/gh.h"
#include "gh/remote_url.h"
#include "gh/user.h"
#include <stdio.h>

static const char* state_name(u8 s) { return s == GH_AUTH_OK ? "ok" : s == GH_AUTH_TIMEOUT ? "timeout" : "error"; }

static void print_status(const GhAuthStatus* s) {
    if (!s->accounts.count) printf("not signed in\n");
    for (u32 i = 0; i < s->accounts.count; ++i) {
        const GhAccount* a = &s->accounts.data[i];
        printf("%s  %s  %s%s  source=%s protocol=%s scopes=[%s]\n", gh_auth_str(s, a->host), gh_auth_str(s, a->login),
               state_name(a->state), a->active ? " active" : "", gh_auth_str(s, a->token_source),
               gh_auth_str(s, a->git_protocol), gh_auth_str(s, a->scopes));
        if (a->error) printf("    %s\n", gh_auth_str(s, a->error));
    }
}

CLI_CMD(cmd_gh_auth, "gh-auth", "[--host H]", "gh sign-in state per host (gh auth status)") {
    if (!cli_need_tools(true)) return 1;
    GhAuthStatus s;
    Err err;
    if (!gh_auth_status(cli_value(argc, argv, "--host"), nullptr, &s, &err)) return cli_fail("%s", err.msg);
    print_status(&s);
    gh_auth_free(&s);
    return 0;
}

CLI_CMD(cmd_gh_login, "gh-login", "[--host H]", "Sign in with gh in a new console (gh auth login --web)") {
    if (!cli_need_tools(true)) return 1;
    GhAuthStatus s;
    Err err;
    const bool ok = gh_auth_login(cli_value(argc, argv, "--host"), nullptr, &s, &err);
    print_status(&s);
    gh_auth_free(&s);
    return ok ? 0 : cli_fail("%s", err.msg);
}

CLI_CMD(cmd_gh_user, "gh-user", "[--host H]", "The signed-in GitHub user (gh api user) and its noreply email") {
    if (!cli_need_tools(true)) return 1;
    const char* host = cli_value(argc, argv, "--host");
    GhUser u;
    Err err;
    if (!gh_user_get(host, nullptr, &u, &err)) return cli_fail("%s", err.msg);
    char noreply[512];
    gh_user_noreply_email(&u, host, noreply, sizeof(noreply));
    printf("login    %s\nid       %llu\nname     %s\nemail    %s\nnoreply  %s\nurl      %s\n", u.login,
           (unsigned long long)u.id, u.name, u.email[0] ? u.email : "(private)", noreply, u.html_url);
    return 0;
}

static const char* kind_name(u8 k) {
    switch (k) {
        case GH_URL_HTTPS: return "https";
        case GH_URL_HTTP: return "http";
        case GH_URL_SSH: return "ssh";
        case GH_URL_SCP: return "scp";
        default: return "git";
    }
}

CLI_CMD(cmd_gh_url, "gh-url", "<remote-url> [--base B --branch X [--head-owner O]] [--auth]",
        "Parse a GitHub remote URL; derived clone / web / compare URLs; --auth: the git credential override") {
    static const char* const valued[] = { "--base", "--branch", "--head-owner", nullptr };
    const char* url = cli_positional(argc, argv, 0, valued);
    if (!url) return cli_fail("usage: gh-url <remote-url>");
    GhRemoteUrl u;
    if (!gh_remote_url_parse(url, &u)) return cli_fail("not a GitHub-style repository URL: %s", url);
    char buf[2048];
    printf("kind     %s\nhost     %s\nport     %u\nowner    %s\nname     %s\n", kind_name(u.kind), u.host, u.port, u.owner,
           u.name);
    if (gh_url_https_clone(u.host, u.owner, u.name, buf, sizeof(buf))) printf("https    %s\n", buf);
    if (gh_url_ssh_clone(u.host, u.owner, u.name, buf, sizeof(buf))) printf("ssh      %s\n", buf);
    if (gh_url_html(u.host, u.owner, u.name, buf, sizeof(buf))) printf("web      %s\n", buf);
    const char* base = cli_value(argc, argv, "--base");
    const char* branch = cli_value(argc, argv, "--branch");
    if (base && branch) {
        const char* head_owner = cli_value(argc, argv, "--head-owner");
        if (!gh_url_compare(u.host, u.owner, u.name, base, head_owner ? head_owner : u.owner, branch, buf, sizeof(buf)))
            return cli_fail("cannot build the compare URL");
        printf("compare  %s\n", buf);
    }
    if (cli_flag(argc, argv, "--auth")) {
        if (!cli_need_tools(true)) return 1;
        char host[256], helper[1200];
        if (gh_auth_for_url(nullptr, url, host, sizeof(host), helper, sizeof(helper)))
            printf("cred     credential.https://%s.helper=%s\n", host, helper);
        else
            printf("cred     (none: the user's own git credential setup)\n");
    }
    return 0;
}
