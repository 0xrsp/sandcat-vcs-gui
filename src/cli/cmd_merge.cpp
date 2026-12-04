// Merge family: merge, rebase, cherry-pick, revert, reset, continue, abort, skip, resolve.
#include "cli/cli.h"
#include "git/git.h"
#include "git/merge.h"
#include <stdio.h>
#include <string.h>

static int merge_result(const char* what, bool ok, const GitOpResult& res, const Err& err) {
    if (!ok) {
        cli_fail("%s failed [%s]: %s", what, git_fail_name(res.fail), err.msg);
        if (res.fail == GF_UNMERGED) fprintf(stderr, "hint: resolve the conflicts (`resolve`), then `continue`, or `abort`\n");
        return 1;
    }
    printf("%s: %s\n", what, git_outcome_name(res.outcome));
    if (res.outcome == GO_CONFLICTS) printf("resolve the conflicts (`resolve <repo> <path> --ours|--theirs|--mark`), then `continue` (or `abort`)\n");
    return 0;
}

// "merge", "rebase", "cherry-pick", "revert" -> GitSeqOp; null -> GSEQ_AUTO.
static bool parse_seq(const char* s, u8* op) {
    if (!s) {
        *op = GSEQ_AUTO;
        return true;
    }
    for (u8 i = GSEQ_MERGE; i <= GSEQ_REVERT; ++i)
        if (!strcmp(s, git_seq_name(i))) {
            *op = i;
            return true;
        }
    return false;
}

CLI_CMD(cmd_merge, "merge", "<repo> <rev> [--squash]", "Merge a branch / commit into the current branch") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* rev = cli_positional(argc, argv, 1);
    if (!repo || !rev) return cli_fail("usage: merge <repo> <rev> [--squash]");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const bool squash = cli_flag(argc, argv, "--squash");
    const bool ok = squash ? git_merge_squash(repo, rev, &res, &err) : git_merge(repo, rev, &res, &err);
    return merge_result(squash ? "squash merge" : "merge", ok, res, err);
}

CLI_CMD(cmd_rebase, "rebase", "<repo> <onto>", "Rebase the current branch onto a revision") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* onto = cli_positional(argc, argv, 1);
    if (!repo || !onto) return cli_fail("usage: rebase <repo> <onto>");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const bool ok = git_rebase(repo, onto, &res, &err);
    return merge_result("rebase", ok, res, err);
}

CLI_CMD(cmd_cherry_pick, "cherry-pick", "<repo> <sha>... [--x]", "Apply commits onto the current branch (--x: record origin)") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo || !cli_positional(argc, argv, 1)) return cli_fail("usage: cherry-pick <repo> <sha>... [--x]");
    if (!cli_need_tools(false)) return 1;
    const char* shas[64];
    u32 n = 0;
    for (u32 i = 1; n < ARRAY_COUNT(shas); ++i) {
        const char* s = cli_positional(argc, argv, i);
        if (!s) break;
        shas[n++] = s;
    }
    GitOpResult res = {};
    Err err = {};
    const bool ok = git_cherry_pick(repo, shas, n, cli_flag(argc, argv, "--x"), &res, &err);
    return merge_result("cherry-pick", ok, res, err);
}

CLI_CMD(cmd_revert, "revert", "<repo> <sha>", "Revert a commit (merge commits against their first parent)") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* sha = cli_positional(argc, argv, 1);
    if (!repo || !sha) return cli_fail("usage: revert <repo> <sha>");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const bool ok = git_revert(repo, sha, &res, &err);
    return merge_result("revert", ok, res, err);
}

CLI_CMD(cmd_reset, "reset", "<repo> <rev> [--soft | --mixed | --hard]", "Reset the current branch to a revision (default --mixed)") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* rev = cli_positional(argc, argv, 1);
    if (!repo || !rev) return cli_fail("usage: reset <repo> <rev> [--soft|--mixed|--hard]");
    if (!cli_need_tools(false)) return 1;
    const u8 mode = cli_flag(argc, argv, "--soft") ? GRESET_SOFT : cli_flag(argc, argv, "--hard") ? GRESET_HARD : GRESET_MIXED;
    Err err = {};
    if (!git_reset(repo, mode, rev, &err)) return cli_fail("reset failed: %s", err.msg);
    printf("reset: done\n");
    return 0;
}

static int seq_cmd(int argc, char** argv, const char* what,
                   bool (*fn)(const char*, u8, GitOpResult*, Err*)) {
    const char* repo = cli_positional(argc, argv, 0);
    u8 op;
    if (!repo || !parse_seq(cli_positional(argc, argv, 1), &op))
        return cli_fail("usage: %s <repo> [merge|rebase|cherry-pick|revert]", what);
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    const bool ok = fn(repo, op, &res, &err);
    return merge_result(what, ok, res, err);
}

CLI_CMD(cmd_continue, "continue", "<repo> [merge|rebase|cherry-pick|revert]", "Continue the operation in progress after resolving conflicts") {
    return seq_cmd(argc, argv, "continue", git_seq_continue);
}

CLI_CMD(cmd_abort, "abort", "<repo> [merge|rebase|cherry-pick|revert]", "Abort the operation in progress") {
    return seq_cmd(argc, argv, "abort", git_seq_abort);
}

CLI_CMD(cmd_skip, "skip", "<repo> [rebase|cherry-pick|revert]", "Skip the current commit of the operation in progress") {
    return seq_cmd(argc, argv, "skip", git_seq_skip);
}

CLI_CMD(cmd_resolve, "resolve", "<repo> <path> --ours | --theirs | --mark", "Resolve a conflicted file with one side, or mark it resolved as is") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* path = cli_positional(argc, argv, 1);
    const bool ours = cli_flag(argc, argv, "--ours"), theirs = cli_flag(argc, argv, "--theirs"), mark = cli_flag(argc, argv, "--mark");
    if (!repo || !path || ours + theirs + mark != 1) return cli_fail("usage: resolve <repo> <path> --ours|--theirs|--mark");
    if (!cli_need_tools(false)) return 1;
    Err err = {};
    const bool ok = mark ? git_conflict_mark_resolved(repo, &path, 1, &err)
                         : git_conflict_take(repo, path, ours ? GCS_OURS : GCS_THEIRS, &err);
    if (!ok) return cli_fail("resolve failed: %s", err.msg);
    printf("resolved %s\n", path);
    return 0;
}
