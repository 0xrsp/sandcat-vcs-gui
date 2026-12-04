// CLI: repo (open / check a path), init, state (in-progress operation).
#include "cli/cli.h"
#include "core/json.h"
#include "git/repo.h"
#include <stdio.h>

static const char* path_kind_name(u8 k) {
    switch (k) {
    case GIT_PATH_MISSING: return "missing";
    case GIT_PATH_NOT_DIR: return "not-a-directory";
    case GIT_PATH_NOT_REPO: return "not-a-repository";
    case GIT_PATH_REPO_ROOT: return "repository";
    case GIT_PATH_REPO_SUBDIR: return "repository-subfolder";
    case GIT_PATH_BARE: return "bare";
    case GIT_PATH_GIT_DIR: return "inside-git-dir";
    default: return "?";
    }
}

CLI_CMD(cmd_repo, "repo", "<path> [--json]", "Classify a folder and show its repository (toplevel, git dir, HEAD, ...)") {
    const char* path = cli_positional(argc, argv, 0);
    if (!path) return cli_fail("usage: repo <path> [--json]");
    if (!cli_need_tools(false)) return 1;
    u8 kind;
    GitRepoInfo info;
    Err err;
    if (!git_repo_check(path, &kind, &info, &err)) return cli_fail("%s", err.msg);
    const bool is_repo = kind == GIT_PATH_REPO_ROOT || kind == GIT_PATH_REPO_SUBDIR || kind == GIT_PATH_BARE || kind == GIT_PATH_GIT_DIR;
    if (cli_flag(argc, argv, "--json")) {
        Vec<char> out = {};
        JsonWriter w;
        jw_init(&w, &out);
        jw_obj_begin(&w);
        jw_key(&w, "kind"); jw_str(&w, path_kind_name(kind));
        if (is_repo) {
            jw_key(&w, "toplevel"); jw_str(&w, git_repo_str(&info, info.toplevel));
            jw_key(&w, "prefix"); jw_str(&w, git_repo_str(&info, info.prefix));
            jw_key(&w, "git_dir"); jw_str(&w, git_repo_str(&info, info.git_dir));
            jw_key(&w, "common_dir"); jw_str(&w, git_repo_str(&info, info.common_dir));
            jw_key(&w, "head_ref"); jw_str(&w, git_repo_str(&info, info.head_ref));
            jw_key(&w, "branch"); jw_str(&w, git_repo_str(&info, info.branch));
            jw_key(&w, "head_sha"); jw_str(&w, git_repo_str(&info, info.head_sha));
            jw_key(&w, "bare"); jw_bool(&w, info.bare);
            jw_key(&w, "unborn"); jw_bool(&w, info.unborn);
            jw_key(&w, "detached"); jw_bool(&w, info.detached);
            jw_key(&w, "shallow"); jw_bool(&w, info.shallow);
            jw_key(&w, "object_format"); jw_str(&w, info.object_format == GIT_OBJECT_SHA256 ? "sha256" : "sha1");
        }
        jw_obj_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    } else {
        printf("kind        %s\n", path_kind_name(kind));
        if (is_repo) {
            printf("toplevel    %s\n", git_repo_str(&info, info.toplevel));
            if (info.prefix) printf("prefix      %s\n", git_repo_str(&info, info.prefix));
            printf("git dir     %s\n", git_repo_str(&info, info.git_dir));
            printf("common dir  %s\n", git_repo_str(&info, info.common_dir));
            printf("HEAD        %s%s\n", info.detached ? "(detached) " : git_repo_str(&info, info.branch),
                   info.unborn ? " (unborn)" : "");
            printf("HEAD sha    %s\n", git_repo_str(&info, info.head_sha));
            printf("format      %s%s%s\n", info.object_format == GIT_OBJECT_SHA256 ? "sha256" : "sha1",
                   info.bare ? ", bare" : "", info.shallow ? ", shallow" : "");
        }
    }
    git_repo_info_free(&info);
    return 0;
}

CLI_CMD(cmd_init, "init", "<dir> [--branch <name>]", "Create a repository (git init -b <name>)") {
    static const char* const valued[] = { "--branch", nullptr };
    const char* dir = cli_positional(argc, argv, 0, valued);
    if (!dir) return cli_fail("usage: init <dir> [--branch <name>]");
    if (!cli_need_tools(false)) return 1;
    Err err;
    if (!git_init(dir, cli_value(argc, argv, "--branch"), &err)) return cli_fail("%s", err.msg);
    printf("initialized %s\n", dir);
    return 0;
}

CLI_CMD(cmd_state, "state", "<repo> [--json]", "In-progress operation: merge / rebase n/m / cherry-pick / revert / am / bisect") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: state <repo> [--json]");
    if (!cli_need_tools(false)) return 1;
    GitRepoState s;
    Err err;
    if (!git_repo_state(repo, &s, &err)) return cli_fail("%s", err.msg);
    if (cli_flag(argc, argv, "--json")) {
        Vec<char> out = {};
        JsonWriter w;
        jw_init(&w, &out);
        jw_obj_begin(&w);
        jw_key(&w, "op"); jw_str(&w, git_repo_op_name(s.op));
        jw_key(&w, "step"); jw_u64(&w, s.step);
        jw_key(&w, "total"); jw_u64(&w, s.total);
        jw_key(&w, "head"); jw_str(&w, git_state_str(&s, s.head));
        jw_key(&w, "onto"); jw_str(&w, git_state_str(&s, s.onto));
        jw_key(&w, "head_name"); jw_str(&w, git_state_str(&s, s.head_name));
        jw_key(&w, "orig_head"); jw_str(&w, git_state_str(&s, s.orig_head));
        jw_key(&w, "message"); jw_str(&w, git_state_str(&s, s.message));
        jw_key(&w, "sequencer"); jw_bool(&w, s.sequencer);
        jw_key(&w, "bisecting"); jw_bool(&w, s.bisecting);
        jw_key(&w, "bisect_start"); jw_str(&w, git_state_str(&s, s.bisect_start));
        jw_obj_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    } else {
        printf("op          %s\n", git_repo_op_name(s.op));
        if (s.total) printf("step        %u/%u\n", s.step, s.total);
        if (s.head) printf("head        %s\n", git_state_str(&s, s.head));
        if (s.onto) printf("onto        %s\n", git_state_str(&s, s.onto));
        if (s.head_name) printf("branch      %s\n", git_state_str(&s, s.head_name));
        if (s.orig_head) printf("orig head   %s\n", git_state_str(&s, s.orig_head));
        if (s.sequencer) printf("sequencer   yes\n");
        if (s.bisecting) printf("bisecting   from %s\n", git_state_str(&s, s.bisect_start));
        if (s.message) printf("message:\n%s\n", git_state_str(&s, s.message));
    }
    git_repo_state_free(&s);
    return 0;
}
