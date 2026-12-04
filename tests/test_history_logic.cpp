// app/history_logic.cpp (compiled into the tests by cmake/tests_history.cmake): paged commit list, search, unpushed
// markers, commit / stash details, the History context-menu operations and the compare counts on temp repositories.
#include "app/history_logic.h"
#include "git/merge.h"
#include "git/refs.h"
#include "git/repo.h"
#include "test.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// ---- helpers --------------------------------------------------------------------------------------------------------

static void hl_append(Vec<char>* v, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    vec_reserve(v, v->count + (u32)n + 1);
    memcpy(v->data + v->count, buf, (size_t)n);
    v->count += (u32)n;
}

static void hl_commit(Vec<char>* s, const char* ref, u32 mark, u64 time, const char* msg, u32 from, u32 merge, const char* file) {
    hl_append(s, "commit %s\nmark :%u\n", ref, mark);
    hl_append(s, "author Dev %u <dev%u@example.com> %llu +0000\n", mark % 3, mark % 3, (unsigned long long)time);
    hl_append(s, "committer Dev %u <dev%u@example.com> %llu +0000\n", mark % 3, mark % 3, (unsigned long long)time);
    hl_append(s, "data %u\n%s\n", (u32)strlen(msg), msg);
    if (from) hl_append(s, "from :%u\n", from);
    if (merge) hl_append(s, "merge :%u\n", merge);
    char content[64];
    snprintf(content, sizeof(content), "v%u\n", mark);
    hl_append(s, "M 644 inline %s\ndata %u\n%s\n", file, (u32)strlen(content), content);
}

// `count` commits on main; every 25th is a merge of a side commit dated before its main neighbours (date order mixes
// the two lines). Built with git fast-import (one process).
static bool hl_make_history(const char* dir, u32 count) {
    Vec<char> s = {};
    u32 side = 1000000;
    for (u32 i = 1; i <= count; ++i) {
        char msg[96];
        if (i % 25 == 0 && i > 10) {
            snprintf(msg, sizeof(msg), "Side work %u", i);
            hl_commit(&s, "refs/heads/side", ++side, 1700000000ull + (u64)(i - 12) * 60 + 7, msg, i - 10, 0, "side.txt");
            snprintf(msg, sizeof(msg), "Merge side %u", i);
            hl_commit(&s, "refs/heads/main", i, 1700000000ull + (u64)i * 60, msg, i - 1, side, "main.txt");
        } else {
            snprintf(msg, sizeof(msg), "Commit %u%s", i, i == 700 ? " needle-in-history" : "");
            hl_commit(&s, "refs/heads/main", i, 1700000000ull + (u64)i * 60, msg, i > 1 ? i - 1 : 0, 0, "main.txt");
        }
    }
    const char* args[] = { "fast-import", "--quiet" };
    GitRun g = {};
    g.cwd = dir;
    g.args = args;
    g.arg_count = 2;
    g.stdin_data = (const u8*)s.data;
    g.stdin_size = s.count;
    ProcResult r;
    const bool ok = git_run(&g, &r);
    if (!ok) {
        char msg[1024];
        git_error_text(&r, msg, sizeof(msg));
        CHECKF(false, "fast-import: %s", msg);
    }
    proc_result_free(&r);
    vec_free(&s);
    return ok && test_git(dir, "reset", "-q", "--hard", "main", nullptr);
}

static void hl_rev_parse(const char* dir, const char* rev, char* out, u32 cap) {
    Vec<char> o = {};
    test_git_out(dir, &o, "rev-parse", rev, nullptr);
    snprintf(out, cap, "%s", o.count ? o.data : "");
    vec_free(&o);
}

static bool hl_file_is(const char* dir, const char* rel, const char* text) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && !strcmp(v.data, text);
    vec_free(&v);
    return ok;
}

static const char* hl_commit_file(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
    return msg;
}

static bool hl_run(const char* repo, HistOp* op, GitOpResult* res) {
    Err e = {};
    const bool ok = hist_op_run(repo, op, res, &e);
    if (!ok && g_verbose) printf("    op %s: %s\n", hist_op_label(op->kind), e.msg);
    return ok;
}

// ---- paged list ----------------------------------------------------------------------------------------------------

TEST(test_hist_paging, "history: pages of a fixed tip line up (no gaps, no duplicates)") {
    char dir[1024];
    test_repo("hist_paging", false, dir, sizeof(dir));
    if (!hl_make_history(dir, 2400)) return;
    char tip[72];
    hl_rev_parse(dir, "HEAD", tip, sizeof(tip));

    GitLog full = {};
    GitLogOpts o;
    o.rev = tip;
    Err e = {};
    CHECK(git_log(dir, &o, &full, &e));
    CHECKF(full.commits.count == 2400 + 2400 / 25, "full log %u commits", full.commits.count);

    HistList l = {};
    u32 pages = 0;
    while (!l.complete && pages < 50) {
        const u32 want = hist_page_size(hist_list_count(&l));
        GitLog page = {};
        CHECK(hist_load_page(dir, tip, hist_list_count(&l), want, nullptr, &page, &e));
        const u32 got = page.commits.count;
        const u32 before = hist_list_count(&l);
        hist_list_append(&l, &page, want);
        CHECKF(hist_list_count(&l) == before + got, "page %u: %u new rows of %u (duplicates)", pages, hist_list_count(&l) - before, got);
        CHECK(page.commits.count == 0);         // ownership moved
        ++pages;
    }
    CHECK(l.complete);
    CHECKF(pages >= 4, "only %u pages", pages);
    CHECK(hist_page_size(0) == HIST_FIRST_PAGE && hist_page_size(300) == 1000 && hist_page_size(100000) == HIST_MAX_PAGE);
    CHECKF(hist_list_count(&l) == full.commits.count, "paged %u vs full %u", hist_list_count(&l), full.commits.count);
    u32 mismatch = 0;
    for (u32 i = 0; i < full.commits.count && i < hist_list_count(&l); ++i)
        if (strcmp(hist_list_sha(&l, i), git_log_str(&full, full.commits.data[i].sha)) != 0) ++mismatch;
    CHECKF(mismatch == 0, "%u rows differ from the unpaged log", mismatch);
    // Lookups by sha, and a repeated page adds nothing.
    CHECK(hist_list_find(&l, tip) == 0);
    const u32 mid = hist_list_count(&l) / 2;
    CHECK(hist_list_find(&l, hist_list_sha(&l, mid)) == (i32)mid);
    CHECK(hist_list_find(&l, "0123456789012345678901234567890123456789") == -1);
    GitLog again = {};
    CHECK(hist_load_page(dir, tip, 0, 300, nullptr, &again, &e));
    const u32 before = hist_list_count(&l);
    hist_list_append(&l, &again, 300);
    CHECK(hist_list_count(&l) == before);
    // A range: commits of main not on side.
    char range[160];
    char side[72];
    hl_rev_parse(dir, "side", side, sizeof(side));
    snprintf(range, sizeof(range), "%s..%s", side, tip);
    GitLog rl = {};
    CHECK(hist_load_page(dir, range, 0, 5000, nullptr, &rl, &e));
    u32 ahead = 0, behind = 0;
    CHECK(git_ahead_behind(dir, tip, side, &ahead, &behind, &e));
    CHECKF(rl.commits.count == ahead && behind == 0, "range %u, ahead %u behind %u", rl.commits.count, ahead, behind);
    CHECK(!hist_load_page(dir, "--all", 0, 10, nullptr, &rl, &e));
    git_log_free(&rl);
    git_log_free(&full);
    hist_list_free(&l);
}

// Pages continued from the frontier (hist_load_after) until the list is complete; checks the rows against `full`
// (same order when `same_order`, else the same set) and returns the number of pages.
static u32 hl_continue_all(const char* dir, const char* rev, const GitLog* full, bool same_order) {
    HistList l = {};
    Err e = {};
    u32 pages = 0, dup_rows = 0;
    while (!l.complete && pages < 200) {
        const u32 want = hist_page_size(hist_list_count(&l));
        GitLog page = {};
        if (!pages) {
            CHECK(hist_load_page(dir, rev, 0, want, nullptr, &page, &e));
        } else if (!l.frontier_count) {
            break;
        } else {
            CHECKF(hist_load_after(dir, rev, l.frontier.data, l.frontier.count, want, nullptr, &page, &e), "%s", e.msg);
        }
        const u32 before = hist_list_count(&l), got = page.commits.count;
        hist_list_append(&l, &page, want);
        dup_rows += got - (hist_list_count(&l) - before);
        ++pages;
    }
    CHECKF(hist_list_count(&l) == full->commits.count, "continued %u vs full %u (%u duplicate rows dropped)",
           hist_list_count(&l), full->commits.count, dup_rows);
    u32 bad = 0;
    for (u32 i = 0; i < full->commits.count && i < hist_list_count(&l); ++i) {
        const char* want = git_log_str(full, full->commits.data[i].sha);
        if (same_order ? strcmp(hist_list_sha(&l, i), want) != 0 : hist_list_find(&l, want) < 0) ++bad;
    }
    CHECKF(bad == 0, "%u rows differ from the unpaged log", bad);
    hist_list_free(&l);
    return pages;
}

TEST(test_hist_continue, "history: pages continued from the frontier match the unpaged log (merges, ranges, skew)") {
    char dir[1024];
    test_repo("hist_continue", false, dir, sizeof(dir));
    if (!hl_make_history(dir, 2400)) return;
    char tip[72], side[72], range[160];
    hl_rev_parse(dir, "HEAD", tip, sizeof(tip));
    hl_rev_parse(dir, "side", side, sizeof(side));
    GitLog full = {};
    GitLogOpts o;
    o.rev = tip;
    Err e = {};
    CHECK(git_log(dir, &o, &full, &e));
    CHECK(hl_continue_all(dir, tip, &full, true) >= 4);
    git_log_free(&full);
    // A range continues with ^left.
    snprintf(range, sizeof(range), "%s..%s", side, tip);
    o.rev = range;
    CHECK(git_log(dir, &o, &full, &e));
    hl_continue_all(dir, range, &full, true);
    git_log_free(&full);
    // Symmetric ranges and empty frontiers are refused (the feed uses --skip / stops).
    GitLog page = {};
    snprintf(range, sizeof(range), "%s...%s", side, tip);
    CHECK(!hist_can_continue(range) && !hist_load_after(dir, range, "abc\n", 4, 10, nullptr, &page, &e));
    CHECK(!hist_load_after(dir, tip, "", 0, 10, nullptr, &page, &e));
    CHECK(!hist_load_after(dir, "-x", "abc\n", 4, 10, nullptr, &page, &e));
    git_log_free(&page);

    // Clock skew: side commits dated far in the future and the past. Order may differ from one walk; the set may not.
    char skew[1024];
    test_repo("hist_skew", false, skew, sizeof(skew));
    Vec<char> s = {};
    for (u32 i = 1; i <= 1500; ++i) {
        const u64 t = i % 7 == 0 ? 1900000000ull + i : i % 11 == 0 ? 1500000000ull + i : 1700000000ull + (u64)i * 60;
        char msg[64];
        snprintf(msg, sizeof(msg), "Skewed %u", i);
        if (i % 40 == 0) {
            hl_commit(&s, "refs/heads/side", 100000 + i, t + 5, msg, i - 30, 0, "s.txt");
            hl_commit(&s, "refs/heads/main", i, t, msg, i - 1, 100000 + i, "m.txt");
        } else {
            hl_commit(&s, "refs/heads/main", i, t, msg, i > 1 ? i - 1 : 0, 0, "m.txt");
        }
    }
    const char* args[] = { "fast-import", "--quiet" };
    GitRun g = {};
    g.cwd = skew;
    g.args = args;
    g.arg_count = 2;
    g.stdin_data = (const u8*)s.data;
    g.stdin_size = s.count;
    ProcResult r;
    CHECK(git_run(&g, &r));
    proc_result_free(&r);
    vec_free(&s);
    char stip[72];
    hl_rev_parse(skew, "main", stip, sizeof(stip));
    o.rev = stip;
    CHECK(git_log(skew, &o, &full, &e));
    CHECKF(full.commits.count == 1500 + 1500 / 40, "%u", full.commits.count);
    hl_continue_all(skew, stip, &full, false);
    git_log_free(&full);
}

TEST(test_hist_search, "history: filter by message / author / sha") {
    char dir[1024];
    test_repo("hist_search", false, dir, sizeof(dir));
    if (!hl_make_history(dir, 200)) return;
    char tip[72];
    hl_rev_parse(dir, "HEAD", tip, sizeof(tip));
    GitLog r = {};
    Err e = {};
    CHECK(git_log_search(dir, tip, "MERGE SIDE 1", 1000, &r, &e));        // case-insensitive message
    CHECKF(r.commits.count == 4, "%u", r.commits.count);                // 100, 125, 150, 175
    git_log_free(&r);
    CHECK(git_log_search(dir, tip, "dev2@example", 1000, &r, &e));        // author email
    CHECK(r.commits.count > 50);
    git_log_free(&r);
    char sha[72];
    hl_rev_parse(dir, "HEAD~37", sha, sizeof(sha));
    sha[9] = 0;
    CHECK(git_log_search(dir, tip, sha, 1000, &r, &e));
    CHECK(r.commits.count >= 1 && !strncmp(git_log_str(&r, r.commits.data[0].sha), sha, 9));
    git_log_free(&r);
}

TEST(test_hist_unpushed, "history: unpushed markers") {
    char dir[1024], origin[1024];
    test_bare_repo("hist_unpushed_origin", origin, sizeof(origin));
    test_repo("hist_unpushed", true, dir, sizeof(dir));
    test_git(dir, "remote", "add", "origin", origin, nullptr);
    test_git(dir, "push", "-q", "-u", "origin", "main", nullptr);
    char pushed[72], a[72], b[72];
    hl_rev_parse(dir, "HEAD", pushed, sizeof(pushed));
    hl_commit_file(dir, "a.txt", "a\n", "Local A");
    hl_rev_parse(dir, "HEAD", a, sizeof(a));
    hl_commit_file(dir, "b.txt", "b\n", "Local B");
    hl_rev_parse(dir, "HEAD", b, sizeof(b));
    GitStrList up = {};
    bool has_up = false;
    Err e = {};
    CHECK(git_unpushed(dir, 1000, &up, &has_up, &e));
    CHECK(has_up && up.items.count == 2);
    HistShaSet set = {};
    hist_sha_set_build(&set, &up);
    CHECK(hist_sha_set_has(&set, a));
    CHECK(hist_sha_set_has(&set, b));
    CHECK(!hist_sha_set_has(&set, pushed));
    CHECK(!hist_sha_set_has(&set, ""));
    hist_sha_set_free(&set);
    CHECK(!hist_sha_set_has(&set, a));
    git_str_list_free(&up);
}

// ---- details ---------------------------------------------------------------------------------------------------------

TEST(test_hist_detail, "history: commit detail, merge vs first parent, stash as a commit") {
    char dir[1024];
    test_repo("hist_detail", true, dir, sizeof(dir));
    test_write(dir, "one.txt", "1\n2\n3\n");
    test_write(dir, "two.txt", "x\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "Two files", "-m", "Body line one.\nBody line two.", nullptr);
    HistDetail d = {};
    Err e = {};
    CHECK(hist_load_commit(dir, "HEAD", &d, &e));
    CHECK(d.d.files.count == 2 && d.added == 4 && d.removed == 0 && d.parent[0] && strlen(d.sha) == 40);
    CHECK(!strcmp(git_log_str(&d.d.log, d.d.log.commits.data[0].body), "Body line one.\nBody line two."));
    DiffFile f = {};
    HistFileRef ref;
    CHECK(!hist_file_ref(&d, 2, &ref));
    CHECK(hist_file_ref(&d, 0, &ref) && !ref.stash && !strcmp(ref.path, "one.txt"));
    CHECK(hist_load_file_diff(dir, &ref, nullptr, &f, &e));
    CHECK(f.added == 3 && f.status == DFS_ADDED);
    diff_file_free(&f);
    CHECK(hist_badge_of('A') == DFS_ADDED && hist_badge_of('R') == DFS_RENAMED && hist_badge_of('M') == DFS_MODIFIED);
    hist_detail_free(&d);
    CHECK(!hist_load_commit(dir, "-x", &d, &e));
    hist_detail_free(&d);

    // Merge commit: files vs the first parent only.
    test_git(dir, "switch", "-q", "-c", "topic", nullptr);
    hl_commit_file(dir, "topic.txt", "t\n", "Topic");
    test_git(dir, "switch", "-q", "main", nullptr);
    hl_commit_file(dir, "main.txt", "m\n", "Main");
    test_git(dir, "merge", "-q", "--no-edit", "topic", nullptr);
    CHECK(hist_load_commit(dir, "HEAD", &d, &e));
    CHECK(d.d.log.commits.data[0].parent_count == 2);
    CHECKF(d.d.files.count == 1 && !strcmp(git_detail_str(&d.d, d.d.files.data[0].path), "topic.txt"), "%u files", d.d.files.count);
    CHECK(hist_file_ref(&d, 0, &ref) && hist_load_file_diff(dir, &ref, nullptr, &f, &e));
    CHECK(f.added == 1);
    diff_file_free(&f);
    hist_detail_free(&d);

    // Stash with a tracked change and an untracked file.
    test_write(dir, "one.txt", "1\nchanged\n3\n");
    test_write(dir, "new.txt", "brand new\n");
    test_git(dir, "stash", "push", "-q", "-u", "-m", "work in progress", nullptr);
    char stash[72];
    hl_rev_parse(dir, "stash@{0}", stash, sizeof(stash));
    CHECK(!hist_load_stash(dir, 0, "0000000000000000000000000000000000000000", &d, &e));
    hist_detail_free(&d);
    CHECK(hist_load_stash(dir, 0, stash, &d, &e));
    CHECK(d.stash && !strcmp(d.sha, stash) && d.untracked_sha[0] && d.d.files.count == 2);
    CHECK(strstr(git_log_str(&d.d.log, d.d.log.commits.data[0].subject), "work in progress") != nullptr);
    for (u32 i = 0; i < d.d.files.count; ++i) {
        const char* path = git_detail_str(&d.d, d.d.files.data[i].path);
        CHECK(hist_file_ref(&d, i, &ref) && ref.stash && ref.untracked == (bool)d.untracked.data[i]);
        CHECK(hist_load_file_diff(dir, &ref, nullptr, &f, &e));
        if (!strcmp(path, "one.txt")) CHECKF(f.added == 1 && f.removed == 1 && !d.untracked.data[i], "one.txt +%u -%u", f.added, f.removed);
        else CHECKF(!strcmp(path, "new.txt") && f.added == 1 && d.untracked.data[i], "%s", path);
        diff_file_free(&f);
    }
    hist_detail_free(&d);
}

// ---- operations ------------------------------------------------------------------------------------------------------

TEST(test_hist_ops_revert_branch_tag, "history: revert, create branch / tag, delete tag") {
    char dir[1024];
    test_repo("hist_ops1", true, dir, sizeof(dir));
    hl_commit_file(dir, "f.txt", "one\n", "Add f");
    hl_commit_file(dir, "f.txt", "two\n", "Change f");
    char head[72], first[72];
    hl_rev_parse(dir, "HEAD", head, sizeof(head));
    hl_rev_parse(dir, "HEAD~1", first, sizeof(first));
    GitOpResult res;
    HistOp op = {};
    op.kind = HOP_REVERT;
    snprintf(op.sha, sizeof(op.sha), "%s", head);
    CHECK(hl_run(dir, &op, &res) && res.outcome == GO_DONE);
    CHECK(hl_file_is(dir, "f.txt", "one\n"));

    op = {};
    op.kind = HOP_CREATE_BRANCH;
    snprintf(op.sha, sizeof(op.sha), "%s", first);
    snprintf(op.name, sizeof(op.name), "from-first");
    CHECK(hl_run(dir, &op, &res));
    char b[72];
    hl_rev_parse(dir, "from-first", b, sizeof(b));
    CHECK(!strcmp(b, first));
    CHECK(!hl_run(dir, &op, &res) && res.fail == GF_EXISTS);     // exists
    snprintf(op.name, sizeof(op.name), "checked-out");
    op.checkout = true;
    CHECK(hl_run(dir, &op, &res));
    Vec<char> o = {};
    test_git_out(dir, &o, "branch", "--show-current", nullptr);
    CHECK(o.count && !strcmp(o.data, "checked-out"));
    test_git(dir, "switch", "-q", "main", nullptr);

    op = {};
    op.kind = HOP_CREATE_TAG;
    snprintf(op.sha, sizeof(op.sha), "%s", first);
    snprintf(op.name, sizeof(op.name), "v1.0");
    CHECK(hl_run(dir, &op, &res));
    snprintf(op.name, sizeof(op.name), "v2.0");
    snprintf(op.message, sizeof(op.message), "Release two\n\nNotes.");
    CHECK(hl_run(dir, &op, &res));
    test_git_out(dir, &o, "cat-file", "-t", "v2.0", nullptr);
    CHECK(o.count && !strcmp(o.data, "tag"));
    test_git_out(dir, &o, "cat-file", "-t", "v1.0", nullptr);
    CHECK(o.count && !strcmp(o.data, "commit"));
    CHECK(!hl_run(dir, &op, &res) && res.fail == GF_EXISTS);

    op = {};
    op.kind = HOP_DELETE_TAG;
    snprintf(op.name, sizeof(op.name), "v1.0");
    CHECK(hl_run(dir, &op, &res));
    test_git_out(dir, &o, "tag", "--list", nullptr);
    CHECK(o.count && !strcmp(o.data, "v2.0"));
    CHECK(!hl_run(dir, &op, &res));
    vec_free(&o);
}

TEST(test_hist_ops_cherry_reset_checkout, "history: cherry-pick onto a branch, reset, checkout commit") {
    char dir[1024];
    test_repo("hist_ops2", true, dir, sizeof(dir));
    test_git(dir, "branch", "target", nullptr);
    hl_commit_file(dir, "pick.txt", "picked\n", "To pick");
    char pick[72];
    hl_rev_parse(dir, "HEAD", pick, sizeof(pick));
    GitOpResult res;
    HistOp op = {};
    op.kind = HOP_CHERRY_PICK;
    snprintf(op.sha, sizeof(op.sha), "%s", pick);
    snprintf(op.name, sizeof(op.name), "target");
    snprintf(op.current, sizeof(op.current), "main");
    // Uncommitted changes: refused, nothing touched.
    test_write(dir, "README.md", "dirty\n");
    CHECK(!hl_run(dir, &op, &res) && res.fail == GF_DIRTY);
    test_git(dir, "checkout", "--", "README.md", nullptr);
    CHECK(hl_run(dir, &op, &res) && res.outcome == GO_DONE);
    Vec<char> o = {};
    test_git_out(dir, &o, "branch", "--show-current", nullptr);
    CHECK(o.count && !strcmp(o.data, "target"));
    CHECK(hl_file_is(dir, "pick.txt", "picked\n"));
    test_git_out(dir, &o, "log", "-1", "--format=%s", nullptr);
    CHECK(o.count && !strcmp(o.data, "To pick"));
    // Onto the current branch (no switch): conflicts are a state.
    test_git(dir, "switch", "-q", "main", nullptr);
    hl_commit_file(dir, "pick.txt", "main side\n", "Main side");
    test_git(dir, "switch", "-q", "target", nullptr);
    hl_commit_file(dir, "pick.txt", "target side\n", "Target side");
    char conflicting[72];
    hl_rev_parse(dir, "main", conflicting, sizeof(conflicting));
    snprintf(op.sha, sizeof(op.sha), "%s", conflicting);
    snprintf(op.current, sizeof(op.current), "target");
    CHECK(hl_run(dir, &op, &res) && res.outcome == GO_CONFLICTS);
    CHECK(git_seq_in_progress(dir) == GSEQ_CHERRY_PICK);
    test_git(dir, "cherry-pick", "--abort", nullptr);

    // Reset soft / mixed / hard.
    char t0[72], t1[72];
    hl_rev_parse(dir, "HEAD~1", t1, sizeof(t1));
    hl_rev_parse(dir, "HEAD~2", t0, sizeof(t0));
    op = {};
    op.kind = HOP_RESET;
    op.reset_mode = GRESET_SOFT;
    snprintf(op.sha, sizeof(op.sha), "%s", t1);
    CHECK(hl_run(dir, &op, &res));
    test_git_out(dir, &o, "diff", "--cached", "--name-only", nullptr);
    CHECK(o.count && !strcmp(o.data, "pick.txt"));               // the undone change stays staged
    op.reset_mode = GRESET_MIXED;
    CHECK(hl_run(dir, &op, &res));
    test_git_out(dir, &o, "diff", "--cached", "--name-only", nullptr);
    CHECK(o.count == 0);
    test_git_out(dir, &o, "diff", "--name-only", nullptr);
    CHECK(o.count && !strcmp(o.data, "pick.txt"));               // ... in the working tree
    op.reset_mode = GRESET_HARD;
    snprintf(op.sha, sizeof(op.sha), "%s", t0);
    CHECK(hl_run(dir, &op, &res));
    test_git_out(dir, &o, "status", "--porcelain", nullptr);
    CHECK(o.count == 0);
    char now[72];
    hl_rev_parse(dir, "HEAD", now, sizeof(now));
    CHECK(!strcmp(now, t0));

    // Checkout commit: detached HEAD at the commit.
    op = {};
    op.kind = HOP_CHECKOUT;
    snprintf(op.sha, sizeof(op.sha), "%s", pick);
    CHECK(hl_run(dir, &op, &res));
    test_git_out(dir, &o, "branch", "--show-current", nullptr);
    CHECK(o.count == 0);
    hl_rev_parse(dir, "HEAD", now, sizeof(now));
    CHECK(!strcmp(now, pick));
    vec_free(&o);
}

TEST(test_hist_compare, "history: compare counts, merge / squash / rebase") {
    char dir[1024];
    test_repo("hist_compare", true, dir, sizeof(dir));
    test_git(dir, "switch", "-q", "-c", "feature", nullptr);
    hl_commit_file(dir, "f1.txt", "1\n", "Feature 1");
    hl_commit_file(dir, "f2.txt", "2\n", "Feature 2");
    hl_commit_file(dir, "f3.txt", "3\n", "Feature 3");
    test_git(dir, "switch", "-q", "main", nullptr);
    hl_commit_file(dir, "m1.txt", "m\n", "Main 1");
    char cur[72], other[72];
    hl_rev_parse(dir, "main", cur, sizeof(cur));
    hl_rev_parse(dir, "feature", other, sizeof(other));
    u32 ahead = 0, behind = 0;
    Err e = {};
    CHECK(git_ahead_behind(dir, cur, other, &ahead, &behind, &e));
    CHECKF(ahead == 1 && behind == 3, "ahead %u behind %u", ahead, behind);
    char range[160];
    snprintf(range, sizeof(range), "%s..%s", cur, other);       // the "behind" tab: commits a merge brings in
    GitLog l = {};
    CHECK(hist_load_page(dir, range, 0, HIST_FIRST_PAGE, nullptr, &l, &e));
    CHECK(l.commits.count == 3 && !strcmp(git_log_str(&l, l.commits.data[0].subject), "Feature 3"));
    git_log_free(&l);
    snprintf(range, sizeof(range), "%s..%s", other, cur);       // "ahead"
    CHECK(hist_load_page(dir, range, 0, HIST_FIRST_PAGE, nullptr, &l, &e));
    CHECK(l.commits.count == 1);
    git_log_free(&l);

    GitOpResult res;
    HistOp op = {};
    op.kind = HOP_SQUASH;
    snprintf(op.name, sizeof(op.name), "feature");
    CHECK(hl_run(dir, &op, &res) && res.outcome == GO_MERGED);
    Vec<char> o = {};
    test_git_out(dir, &o, "diff", "--cached", "--name-only", nullptr);
    CHECK(o.count && strstr(o.data, "f1.txt") && strstr(o.data, "f3.txt"));
    test_git(dir, "reset", "-q", "--hard", nullptr);

    op.kind = HOP_MERGE;
    CHECK(hl_run(dir, &op, &res) && res.outcome == GO_MERGED);
    CHECK(git_ahead_behind(dir, "main", "feature", &ahead, &behind, &e));
    CHECK(behind == 0 && ahead == 2);
    test_git(dir, "reset", "-q", "--hard", "HEAD~1", nullptr);

    op.kind = HOP_REBASE;
    CHECK(hl_run(dir, &op, &res) && res.outcome == GO_REBASED);
    CHECK(git_ahead_behind(dir, "main", "feature", &ahead, &behind, &e));
    CHECK(behind == 0 && ahead == 1);
    vec_free(&o);
}

TEST(test_hist_sanitize, "history: branch / tag names from user input") {
    char out[256];
    struct { const char* in; const char* want; } cases[] = {
        { "my feature", "my-feature" },
        { "  leading and trailing  ", "leading-and-trailing" },
        { "a..b", "a.b" },
        { "-x", "x" },
        { ".hidden/.x", "hidden/x" },
        { "fix: crash ~^?*[\\", "fix-crash" },
        { "a//b/", "a/b" },
        { "name.lock", "name" },
        { "x@{y}", "x@-y}" },
        { "@", "" },
        { "feature/ok-1.2", "feature/ok-1.2" },
        { "\xC3\xA4nderung", "\xC3\xA4nderung" },
    };
    for (const auto& c : cases) {
        hist_sanitize_ref_name(c.in, out, sizeof(out));
        CHECKF(!strcmp(out, c.want), "'%s' -> '%s' (want '%s')", c.in, out, c.want);
    }
    char tiny[4];
    hist_sanitize_ref_name("abcdef", tiny, sizeof(tiny));
    CHECK(!strcmp(tiny, "abc"));
}
