// CLI: log (paged history, search, unpushed markers) and show (commit detail with changed files).
#include "cli/cli.h"
#include "core/json.h"
#include "git/log.h"
#include <stdio.h>
#include <stdlib.h>

static const char* ref_kind_name(u8 k) {
    switch (k) {
    case GIT_REF_HEAD: return "head";
    case GIT_REF_LOCAL: return "local";
    case GIT_REF_REMOTE: return "remote";
    case GIT_REF_TAG: return "tag";
    default: return "other";
    }
}

static void json_commit(JsonWriter* w, const GitLog* l, const GitCommit* c, bool unpushed) {
    jw_key(w, "sha"); jw_str(w, git_log_str(l, c->sha));
    jw_key(w, "parents");
    jw_arr_begin(w);
    for (u32 p = 0; p < c->parent_count; ++p) jw_str(w, git_commit_parent(l, c, p));
    jw_arr_end(w);
    jw_key(w, "author"); jw_str(w, git_log_str(l, c->author_name));
    jw_key(w, "author_email"); jw_str(w, git_log_str(l, c->author_email));
    jw_key(w, "author_time"); jw_i64(w, c->author_time);
    jw_key(w, "author_tz"); jw_i64(w, c->author_tz);
    jw_key(w, "committer"); jw_str(w, git_log_str(l, c->committer_name));
    jw_key(w, "committer_email"); jw_str(w, git_log_str(l, c->committer_email));
    jw_key(w, "committer_time"); jw_i64(w, c->committer_time);
    jw_key(w, "subject"); jw_str(w, git_log_str(l, c->subject));
    jw_key(w, "body"); jw_str(w, git_log_str(l, c->body));
    if (c->message) { jw_key(w, "message"); jw_str(w, git_log_str(l, c->message)); }
    jw_key(w, "refs");
    jw_arr_begin(w);
    for (u32 r = 0; r < c->ref_count && c->ref_first + r < l->refs.count; ++r) {
        const GitCommitRef& ref = l->refs.data[c->ref_first + r];
        jw_obj_begin(w);
        jw_key(w, "kind"); jw_str(w, ref_kind_name(ref.kind));
        jw_key(w, "name"); jw_str(w, git_log_str(l, ref.name));
        if (ref.head) { jw_key(w, "head"); jw_bool(w, true); }
        jw_obj_end(w);
    }
    jw_arr_end(w);
    jw_key(w, "unpushed"); jw_bool(w, unpushed);
}

static void print_refs(const GitLog* l, const GitCommit* c) {
    if (!c->ref_count) return;
    printf(" (");
    for (u32 r = 0; r < c->ref_count && c->ref_first + r < l->refs.count; ++r) {
        const GitCommitRef& ref = l->refs.data[c->ref_first + r];
        printf("%s%s%s%s", r ? ", " : "", ref.kind == GIT_REF_TAG ? "tag: " : "", git_log_str(l, ref.name), ref.head ? " <- HEAD" : "");
    }
    printf(")");
}

CLI_CMD(cmd_log, "log",
        "<repo> [rev] [--all] [--path <p>] [--skip <n>] [--limit <n>] [--search <q>] [--grep <q>] [--author <q>] [--json]",
        "Commit history (paged, filtered, searched); '*' marks unpushed commits") {
    static const char* const valued[] = { "--path", "--skip", "--limit", "--search", "--grep", "--author", nullptr };
    const char* repo = cli_positional(argc, argv, 0, valued);
    if (!repo) return cli_fail("usage: log <repo> [rev] [options]");
    if (!cli_need_tools(false)) return 1;
    const char* rev = cli_positional(argc, argv, 1, valued);
    const char* skip = cli_value(argc, argv, "--skip");
    const char* limit = cli_value(argc, argv, "--limit");
    const char* search = cli_value(argc, argv, "--search");
    GitLog log;
    Err err;
    bool ok;
    if (search) {
        ok = git_log_search(repo, rev, search, limit ? (u32)atoi(limit) : 0, &log, &err);
    } else {
        GitLogOpts o;
        o.rev = rev;
        o.all = cli_flag(argc, argv, "--all");
        o.path = cli_value(argc, argv, "--path");
        o.skip = skip ? (u32)atoi(skip) : 0;
        o.max_count = limit ? (u32)atoi(limit) : 50;
        o.grep = cli_value(argc, argv, "--grep");
        o.author = cli_value(argc, argv, "--author");
        o.ignore_case = o.grep || o.author;
        ok = git_log(repo, &o, &log, &err);
    }
    if (!ok) {
        git_log_free(&log);
        return cli_fail("%s", err.msg);
    }
    GitStrList unpushed = {};
    bool has_upstream = false;
    Err uerr;
    git_unpushed(repo, 10000, &unpushed, &has_upstream, &uerr);
    const bool json = cli_flag(argc, argv, "--json");
    Vec<char> out = {};
    JsonWriter w;
    if (json) {
        jw_init(&w, &out);
        jw_arr_begin(&w);
    }
    for (u32 i = 0; i < log.commits.count; ++i) {
        const GitCommit* c = &log.commits.data[i];
        const bool up = git_str_list_contains(&unpushed, git_log_str(&log, c->sha));
        if (json) {
            jw_obj_begin(&w);
            json_commit(&w, &log, c, up);
            jw_obj_end(&w);
        } else {
            printf("%c %.10s %s <%s>", up ? '*' : ' ', git_log_str(&log, c->sha), git_log_str(&log, c->author_name),
                   git_log_str(&log, c->author_email));
            print_refs(&log, c);
            printf("  %s\n", git_log_str(&log, c->subject));
        }
    }
    if (json) {
        jw_arr_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    } else {
        printf("-- %u commits, %u unpushed (%s)\n", log.commits.count, unpushed.items.count,
               has_upstream ? "vs upstream" : "not on any remote");
    }
    git_str_list_free(&unpushed);
    git_log_free(&log);
    return 0;
}

CLI_CMD(cmd_show, "show", "<repo> <rev> [--json]", "Commit detail: full message and changed files (+/- counts)") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* rev = cli_positional(argc, argv, 1);
    if (!repo || !rev) return cli_fail("usage: show <repo> <rev> [--json]");
    if (!cli_need_tools(false)) return 1;
    GitCommitDetail d;
    Err err;
    if (!git_commit_detail(repo, rev, &d, &err)) {
        git_commit_detail_free(&d);
        return cli_fail("%s", err.msg);
    }
    const GitLog* l = &d.log;
    const GitCommit* c = &l->commits.data[0];
    if (cli_flag(argc, argv, "--json")) {
        Vec<char> out = {};
        JsonWriter w;
        jw_init(&w, &out);
        jw_obj_begin(&w);
        json_commit(&w, l, c, false);
        jw_key(&w, "files");
        jw_arr_begin(&w);
        for (u32 i = 0; i < d.files.count; ++i) {
            const GitCommitFile& f = d.files.data[i];
            jw_obj_begin(&w);
            const char st[2] = { f.status, 0 };
            jw_key(&w, "status"); jw_str(&w, st);
            jw_key(&w, "path"); jw_str(&w, git_detail_str(&d, f.path));
            if (f.old_path != f.path) { jw_key(&w, "old_path"); jw_str(&w, git_detail_str(&d, f.old_path)); }
            jw_key(&w, "added"); jw_u64(&w, f.added);
            jw_key(&w, "removed"); jw_u64(&w, f.removed);
            jw_key(&w, "binary"); jw_bool(&w, f.binary);
            jw_obj_end(&w);
        }
        jw_arr_end(&w);
        jw_obj_end(&w);
        printf("%.*s\n", (int)out.count, out.data);
        vec_free(&out);
    } else {
        printf("commit %s", git_log_str(l, c->sha));
        print_refs(l, c);
        printf("\n");
        for (u32 p = 0; p < c->parent_count; ++p) printf("parent %s\n", git_commit_parent(l, c, p));
        printf("Author: %s <%s> %lld %+05d\n", git_log_str(l, c->author_name), git_log_str(l, c->author_email),
               (long long)c->author_time, c->author_tz / 60 * 100 + c->author_tz % 60);
        printf("Commit: %s <%s> %lld\n\n%s\n\n", git_log_str(l, c->committer_name), git_log_str(l, c->committer_email),
               (long long)c->committer_time, git_log_str(l, c->message));
        for (u32 i = 0; i < d.files.count; ++i) {
            const GitCommitFile& f = d.files.data[i];
            if (f.binary) printf("%c  %8s  %s", f.status, "binary", git_detail_str(&d, f.path));
            else printf("%c  +%-4u -%-4u %s", f.status, f.added, f.removed, git_detail_str(&d, f.path));
            if (f.old_path != f.path) printf("  <- %s (%u%%)", git_detail_str(&d, f.old_path), f.score);
            printf("\n");
        }
    }
    git_commit_detail_free(&d);
    return 0;
}
