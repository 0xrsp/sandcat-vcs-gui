// CLI: bench - times the git calls behind the GUI's repository snapshot, history pages and diffs (median of runs).
// Numbers in docs/DESIGN.md §12 come from this on the repositories of tools/perf_data.ps1.
#include "app/history_logic.h"
#include "app/repo_logic.h"
#include "cli/cli.h"
#include "core/timer.h"
#include "git/config.h"
#include "git/diff.h"
#include "git/log.h"
#include "git/refs.h"
#include "git/repo.h"
#include "git/stash.h"
#include "git/status.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

struct BenchCtx {
    const char* repo;
    const char* git_dir;
    const char* common_dir;
    const char* diff_path;
    const char* tip;            // HEAD sha (history pages)
    u32 skip;                   // deep history page
    u32 entries;                // last count seen (printed next to the time)
};

typedef bool (*BenchFn)(BenchCtx* c, Err* err);

bool b_status(BenchCtx* c, Err* err) {
    GitStatus s;
    const bool ok = git_status(c->repo, nullptr, &s, err);
    c->entries = s.entries.count;
    git_status_free(&s);
    return ok;
}

bool b_status_ignored(BenchCtx* c, Err* err) {
    GitStatusOpts o;
    o.ignored_matching = true;
    GitStatus s;
    const bool ok = git_status(c->repo, &o, &s, err);
    c->entries = s.entries.count;
    git_status_free(&s);
    return ok;
}

bool b_state(BenchCtx* c, Err* err) {
    GitRepoState s;
    const bool ok = git_repo_state_read(c->git_dir, &s, err);
    git_repo_state_free(&s);
    return ok;
}

bool b_branches(BenchCtx* c, Err* err) {
    GitRefs r;
    const bool ok = git_branches(c->repo, &r, err);
    c->entries = r.branches.count;
    git_refs_free(&r);
    return ok;
}

// The pre-§12 format: %(upstream:track) and %(upstream:short) for every branch.
bool b_branches_old(BenchCtx* c, Err* err) {
    const char* args[] = { "for-each-ref",
                           "--format=%(refname)%1e%(objectname)%1e%(upstream)%1e%(upstream:short)%1e%(upstream:remotename)%1e"
                           "%(upstream:track,nobracket)%1e%(HEAD)%1e%(symref)%1e%(worktreepath)%1e%(committerdate:raw)%1e"
                           "%(contents:subject)%00",
                           "refs/heads", "refs/remotes" };
    ProcResult pr;
    if (!git_simple(c->repo, args, ARRAY_COUNT(args), &pr)) {
        git_err(err, &pr);
        proc_result_free(&pr);
        return false;
    }
    GitRefs r = {};
    const bool ok = git_branches_parse(pr.out.data, pr.out.count, &r, err);
    proc_result_free(&pr);
    c->entries = r.branches.count;
    git_refs_free(&r);
    return ok;
}

bool b_branches_lazy(BenchCtx* c, Err* err) {
    GitRefs r;
    const bool ok = git_branches_ex(c->repo, GIT_TRACK_GONE_ONLY, &r, err);
    c->entries = r.branches.count;
    git_refs_free(&r);
    return ok;
}

bool b_tags(BenchCtx* c, Err* err) {
    GitTags t = {};
    const bool ok = git_tags(c->repo, &t, err);
    c->entries = t.tags.count;
    git_tags_free(&t);
    return ok;
}

bool b_stash(BenchCtx* c, Err* err) {
    GitStashList l;
    const bool ok = git_stash_list(c->repo, &l, err);
    c->entries = l.entries.count;
    git_stash_list_free(&l);
    return ok;
}

bool b_remotes(BenchCtx* c, Err* err) {
    GitRemotes r;
    const bool ok = git_remotes(c->repo, &r, err);
    c->entries = r.remotes.count;
    git_remotes_free(&r);
    return ok;
}

bool b_unpushed(BenchCtx* c, Err* err) {
    GitStrList l;
    bool up;
    const bool ok = git_unpushed(c->repo, 1000, &l, &up, err);
    c->entries = l.items.count;
    git_str_list_free(&l);
    return ok;
}

bool b_identity(BenchCtx* c, Err* err) {
    GitIdentity id;
    return git_identity(c->repo, &id, err);
}

bool b_recent(BenchCtx* c, Err* err) {
    GitStrList l;
    const bool ok = git_recent_branches(c->repo, 5, &l, err);
    c->entries = l.items.count;
    git_str_list_free(&l);
    return ok;
}

bool snap(BenchCtx* c, u32 parts, u32 threads, Err* err) {
    RepoSnapReq q = {};
    q.repo = c->repo;
    q.git_dir = c->git_dir;
    q.common_dir = c->common_dir;
    q.parts = parts;
    q.threads = threads;
    RepoSnap* s = repo_snap_new();
    const bool ok = s && repo_snap_build(&q, s, err);
    c->entries = s ? s->status.entries.count : 0;
    repo_snap_free(s);
    return ok;
}

// The snapshot as built before §12: every call one after the other, %(upstream:track) of every branch, recent
// branches with their own for-each-ref, unpushed without status' hint.
bool b_snap_old(BenchCtx* c, Err* err) {
    if (!b_status(c, err)) return false;
    const u32 n = c->entries;
    b_state(c, err);
    b_branches_old(c, err);
    b_tags(c, err);
    b_stash(c, err);
    b_remotes(c, err);
    b_unpushed(c, err);
    b_identity(c, err);
    b_recent(c, err);
    c->entries = n;
    return true;
}
bool b_snap_seq(BenchCtx* c, Err* err) { return snap(c, RP_ALL, 1, err); }
bool b_snap_par(BenchCtx* c, Err* err) { return snap(c, RP_ALL, REPO_SNAP_THREADS, err); }
bool b_snap_status(BenchCtx* c, Err* err) { return snap(c, RP_STATUS, REPO_SNAP_THREADS, err); }

bool b_log_page(BenchCtx* c, u32 skip, Err* err) {
    GitLogOpts o;
    o.rev = c->tip;
    o.skip = skip;
    o.max_count = skip ? 10000 : 300;
    GitLog l;
    const bool ok = git_log(c->repo, &o, &l, err);
    c->entries = l.commits.count;
    git_log_free(&l);
    return ok;
}

bool b_log_first(BenchCtx* c, Err* err) { return b_log_page(c, 0, err); }
bool b_log_deep(BenchCtx* c, Err* err) { return b_log_page(c, c->skip, err); }

// The same deep page continued from the list's frontier (the first `skip` commits listed once, untimed).
bool b_log_after(BenchCtx* c, Err* err) {
    static HistList list;
    static const char* for_repo;
    if (for_repo != c->repo) {
        hist_list_free(&list);
        GitLog first;
        if (!hist_load_page(c->repo, c->tip, 0, c->skip, nullptr, &first, err)) return false;
        hist_list_append(&list, &first, c->skip);
        for_repo = c->repo;
    }
    GitLog l;
    const bool ok = hist_load_after(c->repo, c->tip, list.frontier.data, list.frontier.count, 10000, nullptr, &l, err);
    c->entries = l.commits.count;
    git_log_free(&l);
    return ok;
}

bool b_diff(BenchCtx* c, u64 max_bytes, Err* err) {
    DiffOpts o = {};
    o.context = -1;
    o.max_bytes = max_bytes;
    o.max_lines = max_bytes ? 200000 : 0;
    DiffFile f;
    const bool ok = git_diff_worktree(c->repo, c->diff_path, nullptr, &o, &f, err);
    c->entries = f.lines.count;
    diff_file_free(&f);
    return ok;
}

bool b_diff_limited(BenchCtx* c, Err* err) { return b_diff(c, 5 * MiB, err); }
bool b_diff_full(BenchCtx* c, Err* err) { return b_diff(c, 0, err); }

bool b_detail(BenchCtx* c, Err* err) {
    GitCommitDetail d;
    const bool ok = git_commit_detail(c->repo, c->tip, &d, err);
    c->entries = d.files.count;
    git_commit_detail_free(&d);
    return ok;
}

bool b_diff_all(BenchCtx* c, Err* err) {
    DiffOpts o = {};
    o.context = -1;
    o.max_bytes = 5 * MiB;
    o.max_lines = 200000;
    DiffSet s;
    const bool ok = git_diff_revs_all(c->repo, c->tip, nullptr, &o, &s, err);
    c->entries = s.files.count;
    diff_set_free(&s);
    return ok;
}

struct BenchItem {
    const char* name;
    BenchFn fn;
    const char* group;          // --only filter
};

const BenchItem k_items[] = {
    { "status", b_status, "snap" },
    { "status --ignored=matching", b_status_ignored, "snap" },
    { "repo state (files)", b_state, "snap" },
    { "branches (before: track + :short)", b_branches_old, "snap" },
    { "branches (track, no :short)", b_branches, "snap" },
    { "branches (no track, no :short)", b_branches_lazy, "snap" },
    { "tags", b_tags, "snap" },
    { "stash list", b_stash, "snap" },
    { "remotes", b_remotes, "snap" },
    { "unpushed", b_unpushed, "snap" },
    { "identity", b_identity, "snap" },
    { "recent branches", b_recent, "snap" },
    { "snapshot: before (7+ calls, serial)", b_snap_old, "total" },
    { "snapshot: full, serial", b_snap_seq, "total" },
    { "snapshot: full, parallel", b_snap_par, "total" },
    { "snapshot: status only", b_snap_status, "total" },
    { "log: first page", b_log_first, "log" },
    { "log: deep page (--skip)", b_log_deep, "log" },
    { "log: deep page (continued)", b_log_after, "log" },
    { "commit detail of HEAD", b_detail, "log" },
    { "diff of HEAD, all files", b_diff_all, "log" },
    { "diff --diff file (5 MiB cap)", b_diff_limited, "diff" },
    { "diff --diff file (unlimited)", b_diff_full, "diff" },
};

int cmp_f64(const void* a, const void* b) {
    const f64 x = *(const f64*)a, y = *(const f64*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

bool wanted(const char* only, const char* group) {
    if (!only) return true;
    const size_t gl = strlen(group);
    for (const char* p = only; *p;) {
        const char* e = strchr(p, ',');
        const size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == gl && !strncmp(p, group, l)) return true;
        p += l + (e ? 1 : 0);
    }
    return false;
}

}  // namespace

CLI_CMD(cmd_bench, "bench", "<repo> [--runs N] [--only snap,total,log,diff] [--skip N] [--diff <path>]",
        "Times the snapshot git calls, history pages and diffs (median / min / max ms of N runs)") {
    static const char* const valued[] = { "--runs", "--only", "--skip", "--diff", nullptr };
    const char* repo = cli_positional(argc, argv, 0, valued);
    if (!repo) return cli_fail("usage: bench <repo> [--runs N] [--only groups] [--skip N] [--diff <path>]");
    if (!cli_need_tools(false)) return 1;
    const char* runs_s = cli_value(argc, argv, "--runs");
    const u32 runs = runs_s && atoi(runs_s) > 0 ? (u32)atoi(runs_s) : 5;
    const char* only = cli_value(argc, argv, "--only");
    const char* skip_s = cli_value(argc, argv, "--skip");
    GitRepoInfo info;
    Err err = {};
    if (!git_repo_open(repo, &info, &err)) return cli_fail("%s", err.msg);
    char tip[80] = "";
    bool unborn = false;
    git_head_commit(repo, tip, sizeof(tip), &unborn, nullptr);
    BenchCtx c = {};
    c.repo = repo;
    c.git_dir = git_repo_str(&info, info.git_dir);
    c.common_dir = git_repo_str(&info, info.common_dir);
    c.diff_path = cli_value(argc, argv, "--diff");
    c.tip = tip;
    c.skip = skip_s ? (u32)atoi(skip_s) : 50000;
    printf("%-40s %9s %9s %9s  %s\n", "", "median", "min", "max", "items");
    f64* t = (f64*)malloc(sizeof(f64) * runs);
    for (const BenchItem& it : k_items) {
        if (!wanted(only, it.group)) continue;
        if ((it.fn == b_diff_limited || it.fn == b_diff_full) && !c.diff_path) continue;
        if ((it.group[0] == 'l') && !tip[0]) continue;
        bool ok = true;
        err = {};
        for (u32 r = 0; r < runs && ok; ++r) {
            const f64 t0 = timer_now();
            ok = it.fn(&c, &err);
            t[r] = (timer_now() - t0) * 1000.0;
        }
        if (!ok) {
            printf("%-40s failed: %s\n", it.name, err.msg);
            continue;
        }
        qsort(t, runs, sizeof(f64), cmp_f64);
        printf("%-40s %9.1f %9.1f %9.1f  %u\n", it.name, t[runs / 2], t[0], t[runs - 1], c.entries);
        fflush(stdout);
    }
    free(t);
    git_repo_info_free(&info);
    return 0;
}
