// Performance work (docs/DESIGN.md §12): branch listing without per-branch track walks, status' ignored paths, the
// total cap of git_diff_revs_all, and the repository snapshot built in parts / concurrently (app/repo_logic.cpp).
#include "app/history_logic.h"
#include "app/repo_logic.h"
#include "git/diff.h"
#include "git/log.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

// main ahead 2 / behind 1 of origin/main; feature's upstream deleted on the remote; a tag, a stash, an ignored folder.
static bool pf_repo(char* dir, u32 cap) {
    char origin[1024], other[1024];
    test_bare_repo("perf_origin", origin, sizeof(origin));
    test_repo("perf_repo", true, dir, cap);
    test_git(dir, "remote", "add", "origin", origin, nullptr);
    test_git(dir, "push", "-q", "-u", "origin", "main", nullptr);
    test_dir("perf_other", other, sizeof(other));
    test_git(other, "clone", "-q", origin, ".", nullptr);
    test_git(other, "commit", "-q", "--allow-empty", "-m", "theirs", nullptr);
    test_git(other, "push", "-q", "origin", "main", nullptr);
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "mine 1", nullptr);
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "mine 2", nullptr);
    test_git(dir, "fetch", "-q", nullptr);
    test_git(dir, "checkout", "-q", "-b", "feature", nullptr);
    test_git(dir, "push", "-q", "-u", "origin", "feature", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);
    test_git(dir, "push", "-q", "origin", "--delete", "feature", nullptr);
    test_git(dir, "branch", "-q", "--track", "follows-main", "origin/main", nullptr);
    test_git(dir, "tag", "v1", nullptr);
    test_write(dir, "stashed.txt", "x\n");
    test_git(dir, "add", "stashed.txt", nullptr);
    test_git(dir, "stash", "push", "-q", "-m", "wip", nullptr);
    test_write(dir, ".gitignore", "out/\n*.obj\n");
    test_write(dir, "out/a/b.txt", "built\n");
    test_write(dir, "src/x.obj", "obj\n");
    test_write(dir, "src/new.txt", "new\n");
    return test_write(dir, "README.md", "changed\n");
}

TEST(test_perf_branches_gone_only, "perf: branches without track walks (gone from the ref list, short upstream names)") {
    char dir[1024];
    pf_repo(dir, sizeof(dir));
    GitRefs all, lazy;
    Err err;
    CHECKF(git_branches_ex(dir, GIT_TRACK_ALL, &all, &err), "%s", err.msg);
    CHECKF(git_branches_ex(dir, GIT_TRACK_GONE_ONLY, &lazy, &err), "%s", err.msg);
    CHECK(all.branches.count == lazy.branches.count && all.head == lazy.head);
    for (u32 i = 0; i < all.branches.count && i < lazy.branches.count; ++i) {
        const GitBranch& a = all.branches.data[i];
        const GitBranch& b = lazy.branches.data[i];
        CHECKF(a.upstream_gone == b.upstream_gone, "%s: gone %d vs %d", git_refs_str(&all, a.name), a.upstream_gone, b.upstream_gone);
        CHECK(!strcmp(git_refs_str(&all, a.upstream_name), git_refs_str(&lazy, b.upstream_name)));
        CHECK(b.ahead == 0 && b.behind == 0);
    }
    const u32 m = git_refs_find(&all, "main", false);
    CHECK(m != ~0u && all.branches.data[m].ahead == 2 && all.branches.data[m].behind == 1);
    CHECK(m != ~0u && !strcmp(git_refs_str(&lazy, lazy.branches.data[m].upstream_name), "origin/main"));
    const u32 f = git_refs_find(&lazy, "feature", false);
    CHECK(f != ~0u && lazy.branches.data[f].upstream_gone);
    const u32 fm = git_refs_find(&lazy, "follows-main", false);
    CHECK(fm != ~0u && !lazy.branches.data[fm].upstream_gone);
    git_refs_free(&all);
    git_refs_free(&lazy);
    // A local upstream (branch.x.remote = "."): short name without refs/heads/.
    test_git(dir, "branch", "-q", "--track", "on-main", "main", nullptr);
    CHECK(git_branches_ex(dir, GIT_TRACK_GONE_ONLY, &lazy, &err));
    const u32 om = git_refs_find(&lazy, "on-main", false);
    CHECK(om != ~0u && !strcmp(git_refs_str(&lazy, lazy.branches.data[om].upstream_name), "main") && !lazy.branches.data[om].upstream_gone);
    git_refs_free(&lazy);
}

TEST(test_perf_status_ignored, "perf: status --ignored=matching lists ignored folders whole") {
    char dir[1024];
    pf_repo(dir, sizeof(dir));
    test_write(dir, "keep/tracked.txt", "t\n");
    test_git(dir, "add", "-f", "keep/tracked.txt", nullptr);
    test_write(dir, ".gitignore", "out/\n*.obj\nkeep/\n");
    test_write(dir, "keep/other.txt", "o\n");
    GitStatusOpts o;
    o.ignored_matching = true;
    GitStatus s;
    Err err;
    CHECKF(git_status(dir, &o, &s, &err), "%s", err.msg);
    bool out_dir = false, obj = false, keep_whole = false, keep_file = false, untracked = false;
    for (u32 i = 0; i < s.entries.count; ++i) {
        const GitStatusEntry& e = s.entries.data[i];
        const char* p = git_status_str(&s, e.path);
        if (e.kind == GSK_IGNORED && !strcmp(p, "out/")) out_dir = true;
        if (e.kind == GSK_IGNORED && !strcmp(p, "src/x.obj")) obj = true;
        if (e.kind == GSK_IGNORED && !strcmp(p, "keep/")) keep_whole = true;     // has a tracked file: never whole
        if (e.kind == GSK_IGNORED && !strcmp(p, "keep/other.txt")) keep_file = true;
        if (e.kind == GSK_UNTRACKED && !strcmp(p, "src/new.txt")) untracked = true;
    }
    CHECK(out_dir && obj && !keep_whole && keep_file && untracked);
    git_status_free(&s);
    // Without the option: no '!' entries.
    CHECK(git_status(dir, nullptr, &s, &err));
    u32 ignored = 0;
    for (u32 i = 0; i < s.entries.count; ++i) ignored += s.entries.data[i].kind == GSK_IGNORED;
    CHECK(ignored == 0);
    git_status_free(&s);
}

TEST(test_perf_diff_total_cap, "perf: git_diff_revs_all stops at max_total_bytes") {
    char dir[1024];
    test_repo("perf_diffcap", true, dir, sizeof(dir));
    char name[64], text[4096];
    for (u32 i = 0; i < 40; ++i) {
        snprintf(name, sizeof(name), "f%02u.txt", i);
        u32 n = 0;
        for (u32 k = 0; k < 60; ++k) n += (u32)snprintf(text + n, sizeof(text) - n, "line %u of file %u\n", k, i);
        test_write(dir, name, text);
    }
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "forty files", nullptr);
    DiffSet all, cut;
    Err err;
    CHECKF(git_diff_revs_all(dir, "HEAD", nullptr, nullptr, &all, &err), "%s", err.msg);
    CHECK(all.files.count == 40 && !all.truncated);
    DiffOpts o = {};
    o.context = -1;
    o.max_total_bytes = 16 * 1024;
    CHECKF(git_diff_revs_all(dir, "HEAD", nullptr, &o, &cut, &err), "%s", err.msg);
    CHECKF(cut.truncated && cut.files.count > 0 && cut.files.count < 40, "%u files, truncated %d", cut.files.count, cut.truncated);
    for (u32 i = 0; i < cut.files.count; ++i) {
        const DiffFile& f = cut.files.data[i];
        CHECK(!strcmp(diff_str(&f, f.path), diff_str(&all.files.data[i], all.files.data[i].path)));
        CHECK(f.added == 60 && f.lines.count == all.files.data[i].lines.count);
    }
    diff_set_free(&all);
    diff_set_free(&cut);
}

TEST(test_perf_log_stdin, "perf: git log with revisions on stdin") {
    char dir[1024];
    test_repo("perf_logstdin", true, dir, sizeof(dir));
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "two", nullptr);
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "three", nullptr);
    Vec<char> sha = {};
    test_git_out(dir, &sha, "rev-parse", "HEAD~1", nullptr);
    char in[128];
    snprintf(in, sizeof(in), "%s\n", sha.data);
    GitLogOpts o;
    o.stdin_revs = in;
    o.stdin_len = (u32)strlen(in);
    GitLog l;
    Err err;
    CHECKF(git_log(dir, &o, &l, &err), "%s", err.msg);
    CHECK(l.commits.count == 2 && !strcmp(git_log_str(&l, l.commits.data[0].sha), sha.data));
    git_log_free(&l);
    o.stdin_len = 0;        // empty: refused (git would list HEAD)
    CHECK(!git_log(dir, &o, &l, &err));
    git_log_free(&l);
    vec_free(&sha);
}

TEST(test_perf_output_caps, "perf: log / blob output caps keep memory bounded") {
    char dir[1024];
    test_repo("perf_caps", true, dir, sizeof(dir));
    for (u32 i = 0; i < 50; ++i) test_git(dir, "commit", "-q", "--allow-empty", "-m", "a commit with a message", nullptr);
    GitLogOpts o;
    o.max_bytes = 2000;
    GitLog l;
    Err err;
    CHECKF(git_log(dir, &o, &l, &err), "%s", err.msg);
    CHECKF(l.truncated && l.commits.count > 0 && l.commits.count < 51, "%u commits, truncated %d", l.commits.count, l.truncated);
    // A page cut by the cap doesn't end the list.
    HistList hl = {};
    const u32 got = l.commits.count;
    hist_list_append(&hl, &l, 300);
    CHECK(!hl.complete && hist_list_count(&hl) == got && hl.frontier_count == 1);
    hist_list_free(&hl);
    // Not even one commit fits: an error, not an empty list.
    o.max_bytes = 40;
    CHECK(!git_log(dir, &o, &l, &err) && strstr(err.msg, "larger than"));
    git_log_free(&l);
    // Blob bytes: the caller's max bounds the read.
    char big[8192];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;
    test_write(dir, "big.bin", big);
    test_git(dir, "add", "big.bin", nullptr);
    test_git(dir, "commit", "-q", "-m", "big", nullptr);
    Vec<u8> bytes;
    CHECK(git_blob_bytes(dir, "HEAD", "big.bin", 0, &bytes, &err) && bytes.count == sizeof(big) - 1);
    vec_free(&bytes);
    CHECK(!git_blob_bytes(dir, "HEAD", "big.bin", 1000, &bytes, &err) && strstr(err.msg, "too large"));
    vec_free(&bytes);
}

// ---- snapshot -------------------------------------------------------------------------------------------------------

static RepoSnap* pf_build(const char* dir, u32 parts, u32 threads, const RepoSnap* prev) {
    Vec<char> gd = {};
    test_git_out(dir, &gd, "rev-parse", "--absolute-git-dir", nullptr);
    RepoSnap* s = repo_snap_new();
    if (prev) CHECK(repo_snap_copy(prev, RP_ALL & ~parts, s));
    RepoSnapReq q = {};
    q.repo = dir;
    q.git_dir = gd.data;
    q.parts = parts;
    q.threads = threads;
    Err err;
    const bool ok = repo_snap_build(&q, s, &err);
    CHECKF(ok, "%s", err.msg);
    vec_free(&gd);
    return s;
}

static bool pf_same(const RepoSnap* a, const RepoSnap* b) {
    return a->status.entries.count == b->status.entries.count && a->refs.branches.count == b->refs.branches.count &&
           a->refs.head == b->refs.head && a->tags.tags.count == b->tags.tags.count &&
           a->stashes.entries.count == b->stashes.entries.count && a->remotes.remotes.count == b->remotes.remotes.count &&
           a->unpushed.items.count == b->unpushed.items.count && a->has_upstream == b->has_upstream &&
           a->recent.items.count == b->recent.items.count && !strcmp(a->identity.name, b->identity.name) &&
           !strcmp(a->default_branch, b->default_branch) && a->ignored.items.count == b->ignored.items.count;
}

TEST(test_perf_snapshot, "perf: snapshot parts, concurrent build, copies of unchanged parts") {
    char dir[1024];
    pf_repo(dir, sizeof(dir));
    test_git(dir, "checkout", "-q", "feature", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);
    RepoSnap* serial = pf_build(dir, RP_ALL, 1, nullptr);
    RepoSnap* par = pf_build(dir, RP_ALL, REPO_SNAP_THREADS, nullptr);
    CHECK(pf_same(serial, par));
    const RepoSnap* s = par;
    CHECKF(s->partial_error[0] == 0, "%s", s->partial_error);
    // Ignored paths are split out of the status table.
    bool readme = false;
    for (u32 i = 0; i < s->status.entries.count; ++i) {
        CHECK(s->status.entries.data[i].kind != GSK_IGNORED);
        readme |= !strcmp(git_status_str(&s->status, s->status.entries.data[i].path), "README.md");
    }
    CHECK(readme);
    CHECK(git_str_list_contains(&s->ignored, "out/") && git_str_list_contains(&s->ignored, "src/x.obj"));
    CHECK(repo_ignore_has(&s->ignore, "out\\a\\b.txt") && repo_ignore_has(&s->ignore, "OUT/new") && repo_ignore_has(&s->ignore, "out"));
    CHECK(repo_ignore_has(&s->ignore, "src/x.obj") && !repo_ignore_has(&s->ignore, "src/new.txt") && !repo_ignore_has(&s->ignore, "outer.txt"));
    // The HEAD branch's ahead / behind come from status; others stay 0.
    const GitBranch* hb = s->refs.head < s->refs.branches.count ? &s->refs.branches.data[s->refs.head] : nullptr;
    CHECK(hb && hb->ahead == 2 && hb->behind == 1 && s->status.ahead == 2);
    CHECK(s->unpushed.items.count == 2 && s->has_upstream);
    CHECK(s->stashes.entries.count == 1 && s->tags.tags.count == 1 && s->remotes.remotes.count == 1);
    CHECK(!strcmp(s->default_branch, "main") && s->recent.items.count >= 1);
    CHECK(s->parts == RP_ALL);

    // Status only: the other parts are copies (a new tag isn't seen), status is fresh.
    test_git(dir, "tag", "v2", nullptr);
    test_write(dir, "later.txt", "later\n");
    RepoSnap* st = pf_build(dir, RP_STATUS, REPO_SNAP_THREADS, par);
    CHECK(st->tags.tags.count == 1 && st->status.entries.count == par->status.entries.count + 1);
    CHECK(st->refs.branches.count == par->refs.branches.count && st->stashes.entries.count == 1);
    CHECK(st->unpushed.items.count == 2 && repo_ignore_has(&st->ignore, "out/x"));
    CHECK(st->parts == RP_STATUS);
    // Tags only.
    RepoSnap* tg = pf_build(dir, RP_TAGS, REPO_SNAP_THREADS, st);
    CHECK(tg->tags.tags.count == 2 && tg->status.entries.count == st->status.entries.count);
    // Nothing but the state files (FETCH_HEAD / MERGE_HEAD changed).
    RepoSnap* none = pf_build(dir, 0, REPO_SNAP_THREADS, tg);
    CHECK(pf_same(none, tg));
    repo_snap_free(serial);
    repo_snap_free(par);
    repo_snap_free(st);
    repo_snap_free(tg);
    repo_snap_free(none);
}

TEST(test_perf_snapshot_unborn, "perf: snapshot of an empty repository; opening alongside the first snapshot") {
    char dir[1024];
    test_repo("perf_unborn", false, dir, sizeof(dir));
    test_write(dir, "a.txt", "a\n");
    RepoSnap* s = pf_build(dir, RP_ALL, REPO_SNAP_THREADS, nullptr);
    CHECK(s->status.initial && s->status.entries.count == 1 && s->refs.branches.count == 0 && s->unpushed.items.count == 0);
    CHECKF(s->partial_error[0] == 0, "%s", s->partial_error);
    repo_snap_free(s);

    // Opening: the git dirs come from git_repo_open run as one more job.
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "first", nullptr);
    test_write(dir, ".git/MERGE_HEAD", "0123456789012345678901234567890123456789\n");
    GitRepoInfo info = {};
    RepoSnapReq q = {};
    q.repo = dir;
    q.parts = RP_ALL;
    q.threads = REPO_SNAP_THREADS;
    q.open = &info;
    s = repo_snap_new();
    Err err;
    CHECKF(repo_snap_build(&q, s, &err), "%s", err.msg);
    CHECK(info.git_dir && info.toplevel && !info.unborn && s->state.op == GIT_OP_MERGE);
    repo_snap_free(s);
    git_repo_info_free(&info);
    // Not a repository: fails with git's message, info stays empty.
    char plain[1024];
    test_dir("perf_plain", plain, sizeof(plain));
    q.repo = plain;
    s = repo_snap_new();
    CHECK(!repo_snap_build(&q, s, &err) && strstr(err.msg, "not a git repository") && !info.text.count);
    repo_snap_free(s);
}
