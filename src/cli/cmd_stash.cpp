// stash: list / push / pop / apply / drop / show.
#include "cli/cli.h"
#include "git/git.h"
#include "git/stash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const k_valued[] = { "--message", nullptr };

static int stash_list(const char* repo) {
    GitStashList l;
    Err err = {};
    if (!git_stash_list(repo, &l, &err)) return cli_fail("stash list failed: %s", err.msg);
    for (u32 i = 0; i < l.entries.count; ++i) {
        const GitStashEntry& e = l.entries.data[i];
        printf("stash@{%u}  %.12s  [%s]%s%s  %s\n", e.index, git_stash_str(&l, e.sha), git_stash_str(&l, e.branch),
               e.ours ? "  ours for " : "", e.ours ? git_stash_str(&l, e.our_branch) : "", git_stash_str(&l, e.message));
    }
    git_stash_list_free(&l);
    return 0;
}

static int stash_show(const char* repo, u32 index) {
    GitStashFiles f;
    Err err = {};
    if (!git_stash_files(repo, index, &f, &err)) {
        git_stash_files_free(&f);
        return cli_fail("stash show failed: %s", err.msg);
    }
    printf("stash@{%u} %s%s%s\n", index, f.sha, f.untracked_sha[0] ? "  untracked: " : "", f.untracked_sha);
    for (u32 i = 0; i < f.files.count; ++i) {
        const GitStashFile& sf = f.files.data[i];
        if (sf.old_path != sf.path)
            printf("%c%s %s -> %s\n", sf.status, sf.untracked ? "?" : " ", git_stash_files_str(&f, sf.old_path),
                   git_stash_files_str(&f, sf.path));
        else printf("%c%s %s\n", sf.status, sf.untracked ? "?" : " ", git_stash_files_str(&f, sf.path));
    }
    git_stash_files_free(&f);
    return 0;
}

CLI_CMD(cmd_stash, "stash",
        "<repo> list | push [--untracked] [--message <msg>] [<path>...] | pop [<n>] | apply [<n>] | drop [<n>] | show [<n>]",
        "Stash list / push / pop / apply / drop / files of a stash") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    const char* sub = cli_positional(argc, argv, 1, k_valued);
    if (!repo) return cli_fail("usage: stash <repo> list|push|pop|apply|drop|show ...");
    if (!sub) sub = "list";
    if (!cli_need_tools(false)) return 1;
    const char* nstr = cli_positional(argc, argv, 2, k_valued);
    const u32 index = nstr ? (u32)strtoul(nstr, nullptr, 10) : 0;
    if (!strcmp(sub, "list")) return stash_list(repo);
    if (!strcmp(sub, "show")) return stash_show(repo, index);
    GitOpResult res = {};
    Err err = {};
    bool ok;
    if (!strcmp(sub, "push")) {
        const char* paths[256];
        u32 n = 0;
        for (u32 i = 2; n < ARRAY_COUNT(paths); ++i) {
            const char* p = cli_positional(argc, argv, i, k_valued);
            if (!p) break;
            paths[n++] = p;
        }
        GitStashPushOpts o = {};
        o.include_untracked = cli_flag(argc, argv, "--untracked");
        o.message = cli_value(argc, argv, "--message");
        o.paths = paths;
        o.path_count = n;
        ok = git_stash_push(repo, &o, &res, &err);
    } else if (!strcmp(sub, "pop")) {
        ok = git_stash_pop(repo, index, nullptr, &res, &err);
    } else if (!strcmp(sub, "apply")) {
        ok = git_stash_apply(repo, index, nullptr, &res, &err);
    } else if (!strcmp(sub, "drop")) {
        ok = git_stash_drop(repo, index, nullptr, &res, &err);
    } else {
        return cli_fail("unknown stash subcommand '%s'", sub);
    }
    if (!ok) return cli_fail("stash %s failed [%s]: %s", sub, git_fail_name(res.fail), err.msg);
    printf("stash %s: %s\n", sub, git_outcome_name(res.outcome));
    return 0;
}
