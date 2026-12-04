// CLI: branches (local + remote, tracking, default, recent), tags, ahead-behind.
#include "cli/cli.h"
#include "core/json.h"
#include "git/refs.h"
#include <stdio.h>
#include <stdlib.h>

CLI_CMD(cmd_branches, "branches", "<repo> [--json] [--recent <n>]", "Local and remote branches, upstream tracking, default and recent branches") {
    static const char* const valued[] = { "--recent", nullptr };
    const char* repo = cli_positional(argc, argv, 0, valued);
    if (!repo) return cli_fail("usage: branches <repo> [--json] [--recent <n>]");
    if (!cli_need_tools(false)) return 1;
    GitRefs refs;
    Err err;
    if (!git_branches(repo, &refs, &err)) {
        git_refs_free(&refs);
        return cli_fail("%s", err.msg);
    }
    const char* recent_n = cli_value(argc, argv, "--recent");
    GitStrList recent = {};
    if (!git_recent_branches(repo, recent_n ? (u32)atoi(recent_n) : 5, &recent, &err)) {
        git_refs_free(&refs);
        return cli_fail("%s", err.msg);
    }
    const char* def = git_refs_default_branch(&refs, nullptr);
    if (cli_flag(argc, argv, "--json")) {
        Vec<char> out = {};
        JsonWriter w;
        jw_init(&w, &out);
        jw_obj_begin(&w);
        jw_key(&w, "default"); jw_str(&w, def);
        jw_key(&w, "recent");
        jw_arr_begin(&w);
        for (u32 i = 0; i < recent.items.count; ++i) jw_str(&w, git_str_list_get(&recent, i));
        jw_arr_end(&w);
        jw_key(&w, "branches");
        jw_arr_begin(&w);
        for (u32 i = 0; i < refs.branches.count; ++i) {
            const GitBranch& b = refs.branches.data[i];
            jw_obj_begin(&w);
            jw_key(&w, "name"); jw_str(&w, git_refs_str(&refs, b.name));
            jw_key(&w, "remote_branch"); jw_bool(&w, b.remote_branch);
            jw_key(&w, "remote"); jw_str(&w, git_refs_str(&refs, b.remote));
            jw_key(&w, "sha"); jw_str(&w, git_refs_str(&refs, b.sha));
            jw_key(&w, "head"); jw_bool(&w, b.is_head);
            if (b.upstream) {
                jw_key(&w, "upstream"); jw_str(&w, git_refs_str(&refs, b.upstream_name));
                jw_key(&w, "ahead"); jw_u64(&w, b.ahead);
                jw_key(&w, "behind"); jw_u64(&w, b.behind);
                jw_key(&w, "gone"); jw_bool(&w, b.upstream_gone);
            }
            jw_key(&w, "time"); jw_i64(&w, b.committer_time);
            jw_key(&w, "subject"); jw_str(&w, git_refs_str(&refs, b.subject));
            jw_obj_end(&w);
        }
        jw_arr_end(&w);
        jw_obj_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    } else {
        for (u32 i = 0; i < refs.branches.count; ++i) {
            const GitBranch& b = refs.branches.data[i];
            printf("%c %-30s %.10s", b.is_head ? '*' : ' ', git_refs_str(&refs, b.name), git_refs_str(&refs, b.sha));
            if (b.upstream) {
                printf("  [%s", git_refs_str(&refs, b.upstream_name));
                if (b.upstream_gone) printf(": gone");
                else if (b.ahead || b.behind) printf(": ahead %u, behind %u", b.ahead, b.behind);
                printf("]");
            }
            printf("  %s\n", git_refs_str(&refs, b.subject));
        }
        printf("default: %s\nrecent:", def[0] ? def : "(none)");
        for (u32 i = 0; i < recent.items.count; ++i) printf(" %s", git_str_list_get(&recent, i));
        printf("\n");
    }
    git_str_list_free(&recent);
    git_refs_free(&refs);
    return 0;
}

CLI_CMD(cmd_tags, "tags", "<repo> [--json]", "Tags, newest first (annotated or lightweight, target commit)") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: tags <repo> [--json]");
    if (!cli_need_tools(false)) return 1;
    GitTags tags;
    Err err;
    if (!git_tags(repo, &tags, &err)) {
        git_tags_free(&tags);
        return cli_fail("%s", err.msg);
    }
    const bool json = cli_flag(argc, argv, "--json");
    Vec<char> out = {};
    JsonWriter w;
    if (json) {
        jw_init(&w, &out);
        jw_arr_begin(&w);
    }
    for (u32 i = 0; i < tags.tags.count; ++i) {
        const GitTag& t = tags.tags.data[i];
        if (json) {
            jw_obj_begin(&w);
            jw_key(&w, "name"); jw_str(&w, git_tags_str(&tags, t.name));
            jw_key(&w, "sha"); jw_str(&w, git_tags_str(&tags, t.sha));
            jw_key(&w, "annotated"); jw_bool(&w, t.annotated);
            jw_key(&w, "time"); jw_i64(&w, t.time);
            jw_key(&w, "subject"); jw_str(&w, git_tags_str(&tags, t.subject));
            jw_obj_end(&w);
        } else {
            printf("%-24s %.10s %s  %s\n", git_tags_str(&tags, t.name), git_tags_str(&tags, t.sha),
                   t.annotated ? "annotated  " : "lightweight", git_tags_str(&tags, t.subject));
        }
    }
    if (json) {
        jw_arr_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    }
    git_tags_free(&tags);
    return 0;
}

CLI_CMD(cmd_ahead_behind, "ahead-behind", "<repo> <a> <b>", "Commits in a not in b (ahead) and in b not in a (behind)") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* a = cli_positional(argc, argv, 1);
    const char* b = cli_positional(argc, argv, 2);
    if (!repo || !a || !b) return cli_fail("usage: ahead-behind <repo> <a> <b>");
    if (!cli_need_tools(false)) return 1;
    u32 ahead, behind;
    Err err;
    if (!git_ahead_behind(repo, a, b, &ahead, &behind, &err)) return cli_fail("%s", err.msg);
    printf("ahead %u, behind %u\n", ahead, behind);
    return 0;
}
