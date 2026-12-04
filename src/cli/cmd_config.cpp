// CLI: config (get / set / unset / identity) and remotes.
#include "cli/cli.h"
#include "core/json.h"
#include "git/config.h"
#include <stdio.h>
#include <string.h>

CLI_CMD(cmd_config, "config", "<repo> get|set|unset|identity [<key> [<value>]] [--local|--global]",
        "Read / write one git config key (effective, local or global); identity = user.name + user.email") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* op = cli_positional(argc, argv, 1);
    const char* key = cli_positional(argc, argv, 2);
    const char* value = cli_positional(argc, argv, 3);
    if (!repo || !op) return cli_fail("usage: config <repo> get|set|unset|identity [<key> [<value>]] [--local|--global]");
    if (!cli_need_tools(false)) return 1;
    const u8 scope = cli_flag(argc, argv, "--global") ? GIT_CONFIG_GLOBAL
                     : cli_flag(argc, argv, "--local") ? GIT_CONFIG_LOCAL
                                                        : GIT_CONFIG_EFFECTIVE;
    Err err;
    if (!strcmp(op, "identity")) {
        GitIdentity id;
        if (!git_identity(repo, &id, &err)) return cli_fail("%s", err.msg);
        printf("user.name   %s\nuser.email  %s\n", id.name[0] ? id.name : "(unset)", id.email[0] ? id.email : "(unset)");
        return 0;
    }
    if (!key) return cli_fail("missing key");
    if (!strcmp(op, "get")) {
        char buf[8192];
        bool found;
        if (!git_config_get(repo, scope, key, buf, sizeof(buf), &found, &err)) return cli_fail("%s", err.msg);
        if (!found) {
            printf("(unset)\n");
            return 1;
        }
        printf("%s\n", buf);
        return 0;
    }
    if (!strcmp(op, "set")) {
        if (!value) return cli_fail("missing value");
        if (!git_config_set(repo, scope, key, value, &err)) return cli_fail("%s", err.msg);
        return 0;
    }
    if (!strcmp(op, "unset")) {
        if (!git_config_unset(repo, scope, key, &err)) return cli_fail("%s", err.msg);
        return 0;
    }
    return cli_fail("unknown config operation '%s'", op);
}

CLI_CMD(cmd_remotes, "remotes", "<repo> [--json]", "Remotes with fetch / push URLs") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: remotes <repo> [--json]");
    if (!cli_need_tools(false)) return 1;
    GitRemotes rs;
    Err err;
    if (!git_remotes(repo, &rs, &err)) {
        git_remotes_free(&rs);
        return cli_fail("%s", err.msg);
    }
    const bool json = cli_flag(argc, argv, "--json");
    Vec<char> out = {};
    JsonWriter w;
    if (json) {
        jw_init(&w, &out);
        jw_arr_begin(&w);
    }
    for (u32 i = 0; i < rs.remotes.count; ++i) {
        const GitRemote& r = rs.remotes.data[i];
        if (json) {
            jw_obj_begin(&w);
            jw_key(&w, "name"); jw_str(&w, git_remotes_str(&rs, r.name));
            jw_key(&w, "fetch"); jw_str(&w, git_remotes_str(&rs, r.fetch_url));
            jw_key(&w, "push"); jw_str(&w, git_remotes_str(&rs, r.push_url));
            jw_obj_end(&w);
        } else {
            printf("%-12s %s", git_remotes_str(&rs, r.name), git_remotes_str(&rs, r.fetch_url));
            if (r.push_url != r.fetch_url && strcmp(git_remotes_str(&rs, r.push_url), git_remotes_str(&rs, r.fetch_url)))
                printf("  (push: %s)", git_remotes_str(&rs, r.push_url));
            printf("\n");
        }
    }
    if (json) {
        jw_arr_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    }
    git_remotes_free(&rs);
    return 0;
}
