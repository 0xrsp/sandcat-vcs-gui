#include "cli/cli.h"
#include "cli/diff_cli.h"
#include "git/commit.h"
#include "git/git.h"
#include "git/index.h"
#include <stdio.h>
#include <string.h>

static const char* k_commit_valued[] = { "-m", "--co", "--old", nullptr };

static u32 coauthors(int argc, char** argv, const char** out, u32 cap) {
    u32 n = 0;
    for (int i = 0; i + 1 < argc && n < cap; ++i)
        if (!strcmp(argv[i], "--co")) out[n++] = argv[++i];
    return n;
}

static int do_commit(const char* repo, int argc, char** argv) {
    const char* co[16];
    GitCommitOpts o = {};
    o.message = cli_value(argc, argv, "-m");
    o.amend = cli_flag(argc, argv, "--amend");
    o.allow_empty = cli_flag(argc, argv, "--allow-empty");
    o.coauthors = co;
    o.coauthor_count = coauthors(argc, argv, co, ARRAY_COUNT(co));
    GitCommitResult res;
    Err err = {};
    if (!git_commit_create(repo, &o, &res, &err)) {
        if (git_identity_missing(&err)) fputs("(identity missing)\n", stderr);
        return cli_fail("%s", err.msg);
    }
    printf("%s\n", res.sha);
    return 0;
}

CLI_CMD(cmd_commit, "commit", "<repo> -m <message> [--amend] [--allow-empty] [--co \"Name <email>\"]...",
        "Commit the index (message on stdin to git), print the new sha") {
    const char* repo = cli_positional(argc, argv, 0, k_commit_valued);
    if (!repo || !cli_value(argc, argv, "-m")) return cli_fail("usage: commit <repo> -m <message> [--amend]");
    if (!cli_need_tools(false)) return 1;
    return do_commit(repo, argc, argv);
}

CLI_CMD(cmd_commit_lines, "commit-lines", "<repo> <path> <lines e.g. 3,5-9> -m <message> [--numbers] [--old P]",
        "Commit only the given lines of one file (diff line indices; --numbers: file line numbers)") {
    const char* repo = cli_positional(argc, argv, 0, k_commit_valued);
    const char* path = cli_positional(argc, argv, 1, k_commit_valued);
    const char* spec = cli_positional(argc, argv, 2, k_commit_valued);
    if (!repo || !path || !spec || !cli_value(argc, argv, "-m"))
        return cli_fail("usage: commit-lines <repo> <path> <lines> -m <message>");
    if (!cli_need_tools(false)) return 1;
    const char* old_path = cli_value(argc, argv, "--old");
    DiffFile f;
    Err err = {};
    if (!cli_worktree_diff(repo, path, old_path, nullptr, &f, &err)) {
        diff_file_free(&f);
        return cli_fail("%s", err.msg);
    }
    DiffSelection s = {};
    diff_sel_init(&s, &f, false);
    if (!cli_select_spec(&s, &f, spec, cli_flag(argc, argv, "--numbers"))) {
        diff_sel_free(&s);
        diff_file_free(&f);
        return cli_fail("bad line spec '%s'", spec);
    }
    GitIndexEntry e = {};
    e.path = path;
    e.old_path = old_path;
    e.diff = &f;
    e.sel = &s;
    e.state = diff_sel_state(&s, &f);
    printf("%u of %u change lines selected\n", diff_sel_count(&s, &f), diff_sel_selectable(&f));
    const bool ok = git_index_prepare_commit(repo, &e, 1, &err);
    diff_sel_free(&s);
    diff_file_free(&f);
    if (!ok) return cli_fail("%s", err.msg);
    return do_commit(repo, argc, argv);
}

CLI_CMD(cmd_undo_commit, "undo-commit", "<repo>", "Undo the last commit (soft reset; root commit -> unborn branch)") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: undo-commit <repo>");
    if (!cli_need_tools(false)) return 1;
    GitCommitUndo u;
    Err err = {};
    if (!git_commit_undo(repo, &u, &err)) return cli_fail("%s", err.msg);
    printf("undid %s%s\n%s\n", u.sha, u.was_root ? " (root commit)" : "", u.message.data ? u.message.data : "");
    git_commit_undo_free(&u);
    return 0;
}
