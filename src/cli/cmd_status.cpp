// CLI: status (porcelain v2, with conflict kinds and marker counts).
#include "cli/cli.h"
#include "core/json.h"
#include "git/status.h"
#include <stdio.h>

static const char* kind_name(u8 k) {
    switch (k) {
    case GSK_ORDINARY: return "changed";
    case GSK_RENAME: return "renamed";
    case GSK_COPY: return "copied";
    case GSK_UNMERGED: return "conflicted";
    case GSK_UNTRACKED: return "untracked";
    case GSK_IGNORED: return "ignored";
    default: return "?";
    }
}

CLI_CMD(cmd_status, "status", "<repo> [--json] [--no-untracked]", "Working tree status (porcelain v2) incl. conflicts") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: status <repo> [--json] [--no-untracked]");
    if (!cli_need_tools(false)) return 1;
    GitStatusOpts opts;
    opts.no_untracked = cli_flag(argc, argv, "--no-untracked");
    GitStatus st;
    Err err;
    if (!git_status(repo, &opts, &st, &err)) {
        git_status_free(&st);
        return cli_fail("%s", err.msg);
    }
    const bool json = cli_flag(argc, argv, "--json");
    Vec<char> out = {};
    JsonWriter w;
    if (json) {
        jw_init(&w, &out);
        jw_obj_begin(&w);
        jw_key(&w, "branch"); jw_str(&w, git_status_str(&st, st.branch_head));
        jw_key(&w, "oid"); jw_str(&w, git_status_str(&st, st.branch_oid));
        jw_key(&w, "initial"); jw_bool(&w, st.initial);
        jw_key(&w, "detached"); jw_bool(&w, st.detached);
        jw_key(&w, "upstream"); jw_str(&w, git_status_str(&st, st.upstream));
        if (st.has_ab) {
            jw_key(&w, "ahead"); jw_u64(&w, st.ahead);
            jw_key(&w, "behind"); jw_u64(&w, st.behind);
        }
        jw_key(&w, "entries");
        jw_arr_begin(&w);
    } else {
        printf("## %s%s", st.detached ? "(detached)" : git_status_str(&st, st.branch_head), st.initial ? " (no commits yet)" : "");
        if (st.upstream) printf(" ... %s", git_status_str(&st, st.upstream));
        if (st.has_ab) printf(" [ahead %u, behind %u]", st.ahead, st.behind);
        printf("\n");
    }
    for (u32 i = 0; i < st.entries.count; ++i) {
        const GitStatusEntry& e = st.entries.data[i];
        const char* path = git_status_str(&st, e.path);
        u32 markers = 0;
        if (e.kind == GSK_UNMERGED) git_conflict_markers(repo, path, 0, &markers, nullptr);
        if (json) {
            jw_obj_begin(&w);
            jw_key(&w, "kind"); jw_str(&w, kind_name(e.kind));
            char xy[3] = { e.x, e.y, 0 };
            jw_key(&w, "xy"); jw_str(&w, xy);
            jw_key(&w, "path"); jw_str(&w, path);
            if (e.orig_path) { jw_key(&w, "orig_path"); jw_str(&w, git_status_str(&st, e.orig_path)); jw_key(&w, "score"); jw_u64(&w, e.score); }
            if (e.kind == GSK_UNMERGED) {
                jw_key(&w, "conflict"); jw_str(&w, git_conflict_kind_name(e.conflict));
                jw_key(&w, "markers"); jw_u64(&w, markers);
            }
            if (e.submodule) {
                jw_key(&w, "submodule");
                char f[4] = { e.sub_commit_changed ? 'C' : '.', e.sub_modified ? 'M' : '.', e.sub_untracked ? 'U' : '.', 0 };
                jw_str(&w, f);
            }
            jw_obj_end(&w);
        } else {
            printf("%c%c %-10s %s", e.x, e.y, kind_name(e.kind), path);
            if (e.orig_path) printf("  <- %s (%u%%)", git_status_str(&st, e.orig_path), e.score);
            if (e.kind == GSK_UNMERGED) printf("  [%s, %u marker%s]", git_conflict_kind_name(e.conflict), markers, markers == 1 ? "" : "s");
            if (e.submodule) printf("  [submodule%s%s%s]", e.sub_commit_changed ? " commit" : "", e.sub_modified ? " modified" : "", e.sub_untracked ? " untracked" : "");
            printf("\n");
        }
    }
    if (json) {
        jw_arr_end(&w);
        jw_obj_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    }
    git_status_free(&st);
    return 0;
}
