#include "cli/cli.h"
#include "cli/diff_cli.h"
#include "git/git.h"
#include "git/index.h"
#include <string.h>

static const char* k_index_valued[] = { "--old", "--lines", "--path", nullptr };

// Positional arguments 1.. (paths).
static u32 collect_paths(int argc, char** argv, const char** out, u32 cap) {
    u32 n = 0;
    for (u32 i = 1; n < cap; ++i) {
        const char* p = cli_positional(argc, argv, i, k_index_valued);
        if (!p) break;
        out[n++] = p;
    }
    return n;
}

CLI_CMD(cmd_stage, "stage", "<repo> <path>...", "Stage whole files (git add -A, paths via stdin)") {
    const char* repo = cli_positional(argc, argv, 0, k_index_valued);
    const char* paths[256];
    const u32 n = collect_paths(argc, argv, paths, ARRAY_COUNT(paths));
    if (!repo || !n) return cli_fail("usage: stage <repo> <path>...");
    if (!cli_need_tools(false)) return 1;
    Err err = {};
    if (!git_stage_paths(repo, paths, n, &err)) return cli_fail("%s", err.msg);
    return 0;
}

CLI_CMD(cmd_unstage, "unstage", "<repo> <path>...", "Unstage whole files (git reset; unborn HEAD: git rm --cached)") {
    const char* repo = cli_positional(argc, argv, 0, k_index_valued);
    const char* paths[256];
    const u32 n = collect_paths(argc, argv, paths, ARRAY_COUNT(paths));
    if (!repo || !n) return cli_fail("usage: unstage <repo> <path>...");
    if (!cli_need_tools(false)) return 1;
    Err err = {};
    if (!git_unstage_paths(repo, paths, n, &err)) return cli_fail("%s", err.msg);
    return 0;
}

CLI_CMD(cmd_discard, "discard", "<repo> <path>... [--old P] | <repo> <path> --lines 3,5-9 [--numbers]",
        "Discard whole files (tracked: restore from HEAD, others: Recycle Bin) or selected lines of one file") {
    const char* repo = cli_positional(argc, argv, 0, k_index_valued);
    const char* paths[256];
    const u32 n = collect_paths(argc, argv, paths, ARRAY_COUNT(paths));
    if (!repo || !n) return cli_fail("usage: discard <repo> <path>... [--lines spec]");
    if (!cli_need_tools(false)) return 1;
    const char* old_path = cli_value(argc, argv, "--old");
    Err err = {};
    if (const char* spec = cli_value(argc, argv, "--lines")) {
        DiffFile f;
        if (!cli_worktree_diff(repo, paths[0], old_path, nullptr, &f, &err)) {
            diff_file_free(&f);
            return cli_fail("%s", err.msg);
        }
        DiffSelection s = {};
        diff_sel_init(&s, &f, false);
        const bool ok = cli_select_spec(&s, &f, spec, cli_flag(argc, argv, "--numbers")) && diff_sel_count(&s, &f);
        if (ok && !git_discard_lines(repo, &f, &s, &err)) {
            diff_sel_free(&s);
            diff_file_free(&f);
            return cli_fail("%s", err.msg);
        }
        diff_sel_free(&s);
        diff_file_free(&f);
        return ok ? 0 : cli_fail("no change lines match '%s'", spec);
    }
    GitDiscardFile files[256];
    for (u32 i = 0; i < n; ++i) {
        files[i] = { paths[i], nullptr, DFS_MODIFIED };
        if (old_path && n == 1) {
            files[i].old_path = old_path;
            files[i].status = DFS_RENAMED;
        } else if (!cli_in_head(repo, paths[i])) {
            files[i].status = cli_in_index(repo, paths[i]) ? DFS_ADDED : DFS_UNTRACKED;
        }
    }
    if (!git_discard_files(repo, files, n, &err)) return cli_fail("%s", err.msg);
    return 0;
}

CLI_CMD(cmd_ignore, "ignore", "<repo> <pattern>... | <repo> --path <path>", "Append patterns to .gitignore") {
    const char* repo = cli_positional(argc, argv, 0, k_index_valued);
    if (!repo) return cli_fail("usage: ignore <repo> <pattern>...");
    Err err = {};
    if (const char* p = cli_value(argc, argv, "--path")) {
        char pat[2048];
        if (!git_ignore_pattern_for_path(p, pat, sizeof(pat))) return cli_fail("path too long");
        const char* one[] = { pat };
        return git_ignore_append(repo, one, 1, &err) ? 0 : cli_fail("%s", err.msg);
    }
    const char* pats[256];
    const u32 n = collect_paths(argc, argv, pats, ARRAY_COUNT(pats));
    if (!n) return cli_fail("usage: ignore <repo> <pattern>...");
    return git_ignore_append(repo, pats, n, &err) ? 0 : cli_fail("%s", err.msg);
}
