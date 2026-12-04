#include "test.h"
#include "git/git.h"
#include "git/merge.h"
#include <stdio.h>
#include <string.h>

namespace {

void commit_file(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

bool out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
            const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    got '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

bool file_is(const char* dir, const char* rel, const char* want) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && strcmp(v.data, want) == 0;
    if (!ok) fprintf(stderr, "    %s = '%s', want '%s'\n", rel, v.data ? v.data : "(missing)", want);
    vec_free(&v);
    return ok;
}

// main: c.txt = "base"; branch "theirs": c.txt = "theirs"; main then: c.txt = "ours". Leaves main checked out.
const char* conflict_repo(const char* name, char* dir, u32 cap) {
    test_repo(name, true, dir, cap);
    commit_file(dir, "c.txt", "base\n", "base");
    test_git(dir, "switch", "-q", "-c", "theirs", nullptr);
    commit_file(dir, "c.txt", "theirs\n", "theirs change");
    test_git(dir, "switch", "-q", "main", nullptr);
    commit_file(dir, "c.txt", "ours\n", "ours change");
    return dir;
}

} // namespace

TEST(test_merge_outcomes, "merge up-to-date / fast-forward / merged / squash") {
    char dir[1024];
    test_repo("mo", true, dir, sizeof(dir));
    test_git(dir, "branch", "f", nullptr);
    GitOpResult res;
    Err err = {};
    CHECK(git_merge(dir, "f", &res, &err) && res.outcome == GO_UP_TO_DATE);
    test_git(dir, "switch", "-q", "f", nullptr);
    commit_file(dir, "f.txt", "f\n", "f1");
    test_git(dir, "switch", "-q", "main", nullptr);
    CHECKF(git_merge(dir, "f", &res, &err), "ff: %s", err.msg);
    CHECKF(res.outcome == GO_FAST_FORWARD, "outcome %s", git_outcome_name(res.outcome));
    commit_file(dir, "m.txt", "m\n", "m1");
    test_git(dir, "switch", "-q", "f", nullptr);
    commit_file(dir, "f2.txt", "f2\n", "f2");
    test_git(dir, "switch", "-q", "main", nullptr);
    CHECK(git_merge(dir, "f", &res, &err) && res.outcome == GO_MERGED);
    CHECK(test_git(dir, "rev-parse", "-q", "--verify", "HEAD^2", nullptr));
    CHECK(out_is(dir, "Merge branch 'f'", "log", "-1", "--format=%s"));
    // Squash: staged, HEAD unchanged.
    test_git(dir, "switch", "-q", "f", nullptr);
    commit_file(dir, "s1.txt", "s1\n", "s1");
    commit_file(dir, "s2.txt", "s2\n", "s2");
    test_git(dir, "switch", "-q", "main", nullptr);
    Vec<char> head = {};
    test_git_out(dir, &head, "rev-parse", "HEAD", nullptr);
    CHECKF(git_merge_squash(dir, "f", &res, &err), "squash: %s", err.msg);
    CHECK(res.outcome == GO_MERGED);
    CHECK(out_is(dir, head.data, "rev-parse", "HEAD"));
    CHECK(out_is(dir, "s1.txt\ns2.txt", "diff", "--cached", "--name-only"));
    test_git(dir, "commit", "-q", "-m", "squashed", nullptr);
    CHECK(git_merge_squash(dir, "HEAD~1", &res, &err) && res.outcome == GO_UP_TO_DATE);
    vec_free(&head);
    CHECK(!git_merge(dir, "no-such-branch", &res, &err) && res.fail == GF_ERROR);
    CHECK(!git_merge(dir, "--abort", &res, &err));
}

TEST(test_merge_conflict_continue_abort, "merge conflict: ours / continue, abort") {
    char dir[1024];
    conflict_repo("mcc", dir, sizeof(dir));
    GitOpResult res;
    Err err = {};
    CHECKF(git_merge(dir, "theirs", &res, &err), "merge: %s", err.msg);
    CHECK(res.outcome == GO_CONFLICTS);
    CHECK(git_has_unmerged(dir));
    CHECK(git_seq_in_progress(dir) == GSEQ_MERGE);
    // Continue with unresolved files -> distinct failure.
    CHECK(!git_seq_continue(dir, GSEQ_AUTO, &res, &err) && res.fail == GF_UNMERGED);
    // Another merge while one is in progress.
    CHECK(!git_merge(dir, "theirs", &res, &err));
    CHECKF(res.fail == GF_UNMERGED, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECKF(git_conflict_take(dir, "c.txt", GCS_OURS, &err), "take ours: %s", err.msg);
    CHECK(file_is(dir, "c.txt", "ours\n"));
    CHECK(!git_has_unmerged(dir));
    CHECK(!git_conflict_take(dir, "c.txt", GCS_OURS, &err));     // not conflicted any more
    CHECKF(git_seq_continue(dir, GSEQ_AUTO, &res, &err), "continue: %s", err.msg);
    CHECK(res.outcome == GO_DONE && git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(test_git(dir, "rev-parse", "-q", "--verify", "HEAD^2", nullptr));

    // Abort restores the pre-merge state.
    conflict_repo("mcc2", dir, sizeof(dir));
    CHECK(git_merge(dir, "theirs", &res, &err) && res.outcome == GO_CONFLICTS);
    CHECKF(git_seq_abort(dir, GSEQ_AUTO, &res, &err), "abort: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && file_is(dir, "c.txt", "ours\n"));
    CHECK(!git_seq_abort(dir, GSEQ_AUTO, &res, &err));
    CHECK(!git_seq_skip(dir, GSEQ_MERGE, &res, &err));
}

TEST(test_merge_rebase_conflict, "rebase conflict: theirs / continue, abort") {
    char dir[1024];
    conflict_repo("mrc", dir, sizeof(dir));
    test_git(dir, "switch", "-q", "theirs", nullptr);
    GitOpResult res;
    Err err = {};
    CHECKF(git_rebase(dir, "main", &res, &err), "rebase: %s", err.msg);
    CHECK(res.outcome == GO_CONFLICTS);
    CHECK(git_seq_in_progress(dir) == GSEQ_REBASE);
    // In a rebase "theirs" is the commit being replayed (theirs change).
    CHECKF(git_conflict_take(dir, "c.txt", GCS_THEIRS, &err), "take theirs: %s", err.msg);
    CHECK(file_is(dir, "c.txt", "theirs\n"));
    CHECKF(git_seq_continue(dir, GSEQ_AUTO, &res, &err), "continue: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(out_is(dir, "theirs", "branch", "--show-current"));
    CHECK(out_is(dir, "theirs change\nours change", "log", "-2", "--format=%s"));
    CHECK(git_rebase(dir, "main", &res, &err) && res.outcome == GO_UP_TO_DATE);

    conflict_repo("mrc2", dir, sizeof(dir));
    test_git(dir, "switch", "-q", "theirs", nullptr);
    CHECK(git_rebase(dir, "main", &res, &err) && res.outcome == GO_CONFLICTS);
    CHECK(git_seq_abort(dir, GSEQ_REBASE, &res, &err));
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && file_is(dir, "c.txt", "theirs\n"));
    // Rebase with a dirty tree.
    test_write(dir, "c.txt", "dirty\n");
    CHECK(!git_rebase(dir, "main", &res, &err));
    CHECKF(res.fail == GF_LOCAL_CHANGES, "fail %s: %s", git_fail_name(res.fail), err.msg);
    // A clean rebase.
    test_git(dir, "checkout", "--", "c.txt", nullptr);
    test_git(dir, "switch", "-q", "-c", "side", "main~1", nullptr);
    commit_file(dir, "side.txt", "side\n", "side");
    CHECK(git_rebase(dir, "main", &res, &err) && res.outcome == GO_REBASED);
}

TEST(test_merge_cherry_pick, "cherry-pick: clean, many, conflict + mark resolved + continue, skip") {
    char dir[1024];
    conflict_repo("mcp", dir, sizeof(dir));
    test_git(dir, "switch", "-q", "theirs", nullptr);
    commit_file(dir, "x.txt", "x\n", "x");
    commit_file(dir, "y.txt", "y\n", "y");
    Vec<char> x = {}, y = {}, t = {};
    test_git_out(dir, &x, "rev-parse", "HEAD~1", nullptr);
    test_git_out(dir, &y, "rev-parse", "HEAD", nullptr);
    test_git_out(dir, &t, "rev-parse", "HEAD~2", nullptr);
    test_git(dir, "switch", "-q", "main", nullptr);
    GitOpResult res;
    Err err = {};
    const char* both[] = { x.data, y.data };
    CHECKF(git_cherry_pick(dir, both, 2, true, &res, &err), "pick: %s", err.msg);
    CHECK(res.outcome == GO_DONE && test_exists(dir, "x.txt") && test_exists(dir, "y.txt"));
    Vec<char> body = {};
    test_git_out(dir, &body, "log", "-1", "--format=%b", nullptr);
    CHECK(strstr(body.data, "cherry picked from commit") != nullptr);
    vec_free(&body);
    // Conflict: edit the file by hand, mark resolved, continue.
    const char* one[] = { t.data };
    CHECK(git_cherry_pick(dir, one, 1, false, &res, &err) && res.outcome == GO_CONFLICTS);
    CHECK(git_seq_in_progress(dir) == GSEQ_CHERRY_PICK);
    test_write(dir, "c.txt", "merged by hand\n");
    const char* paths[] = { "c.txt" };
    CHECKF(git_conflict_mark_resolved(dir, paths, 1, &err), "mark: %s", err.msg);
    CHECK(!git_has_unmerged(dir));
    CHECKF(git_seq_continue(dir, GSEQ_AUTO, &res, &err), "continue: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(out_is(dir, "theirs change", "log", "-1", "--format=%s"));
    CHECK(file_is(dir, "c.txt", "merged by hand\n"));
    // Picking an already applied change again: empty -> distinct failure, then skip.
    const char* again[] = { x.data };
    CHECK(!git_cherry_pick(dir, again, 1, false, &res, &err));
    CHECKF(res.fail == GF_EMPTY, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_CHERRY_PICK);
    CHECKF(git_seq_skip(dir, GSEQ_AUTO, &res, &err), "skip: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    vec_free(&x);
    vec_free(&y);
    vec_free(&t);
}

TEST(test_merge_revert, "revert: plain, merge commit, conflict + abort") {
    char dir[1024];
    test_repo("mrv", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "a\n", "add a");
    GitOpResult res;
    Err err = {};
    CHECKF(git_revert(dir, "HEAD", &res, &err), "revert: %s", err.msg);
    CHECK(!test_exists(dir, "a.txt"));
    CHECK(out_is(dir, "Revert \"add a\"", "log", "-1", "--format=%s"));
    // Merge commit: reverted against its first parent.
    test_git(dir, "switch", "-q", "-c", "f", nullptr);
    commit_file(dir, "f.txt", "f\n", "f");
    test_git(dir, "switch", "-q", "main", nullptr);
    commit_file(dir, "m.txt", "m\n", "m");
    test_git(dir, "merge", "-q", "--no-edit", "f", nullptr);
    CHECKF(git_revert(dir, "HEAD", &res, &err), "revert merge: %s", err.msg);
    CHECK(!test_exists(dir, "f.txt") && test_exists(dir, "m.txt"));
    // Conflict: revert a change that was edited again later.
    commit_file(dir, "r.txt", "one\n", "r1");
    commit_file(dir, "r.txt", "two\n", "r2");
    CHECK(git_revert(dir, "HEAD~1", &res, &err) && res.outcome == GO_CONFLICTS);
    CHECK(git_seq_in_progress(dir) == GSEQ_REVERT);
    CHECK(git_seq_abort(dir, GSEQ_AUTO, &res, &err));
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && file_is(dir, "r.txt", "two\n"));
}

TEST(test_merge_reset, "reset soft / mixed / hard") {
    char dir[1024];
    test_repo("mrs", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "a\n", "add a");
    Err err = {};
    CHECK(git_reset(dir, GRESET_SOFT, "HEAD~1", &err));
    CHECK(out_is(dir, "A  a.txt", "status", "--porcelain"));
    test_git(dir, "commit", "-q", "-m", "again", nullptr);
    CHECK(git_reset(dir, GRESET_MIXED, "HEAD~1", &err));
    CHECK(out_is(dir, "?? a.txt", "status", "--porcelain"));
    test_git(dir, "add", "a.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "again", nullptr);
    test_write(dir, "README.md", "dirty\n");
    CHECK(git_reset(dir, GRESET_HARD, "HEAD~1", &err));
    CHECK(out_is(dir, "", "status", "--porcelain"));
    CHECK(!test_exists(dir, "a.txt") && file_is(dir, "README.md", "# test\n"));
    CHECK(!git_reset(dir, GRESET_HARD, "no-such-rev", &err));
    CHECK(!git_reset(dir, GRESET_HARD, "--merge", &err));
}

TEST(test_merge_delete_conflicts, "conflict helpers: modify/delete keep + take deletion") {
    // main deletes d.txt, branch "mod" modifies it.
    char dir[1024];
    test_repo("mdc", true, dir, sizeof(dir));
    commit_file(dir, "d.txt", "base\n", "add d");
    test_git(dir, "switch", "-q", "-c", "mod", nullptr);
    commit_file(dir, "d.txt", "modified\n", "modify d");
    test_git(dir, "switch", "-q", "main", nullptr);
    test_git(dir, "rm", "-q", "d.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "delete d", nullptr);
    GitOpResult res;
    Err err = {};
    CHECK(git_merge(dir, "mod", &res, &err) && res.outcome == GO_CONFLICTS);
    // Ours (main) deleted it: taking ours removes the file.
    CHECKF(git_conflict_take(dir, "d.txt", GCS_OURS, &err), "take ours (deletion): %s", err.msg);
    CHECK(!test_exists(dir, "d.txt") && !git_has_unmerged(dir));
    CHECK(git_seq_abort(dir, GSEQ_AUTO, &res, &err));
    // Theirs (mod) kept it: taking theirs keeps the modified file.
    CHECK(git_merge(dir, "mod", &res, &err) && res.outcome == GO_CONFLICTS);
    CHECKF(git_conflict_take(dir, "d.txt", GCS_THEIRS, &err), "take theirs: %s", err.msg);
    CHECK(file_is(dir, "d.txt", "modified\n") && !git_has_unmerged(dir));
    CHECK(git_seq_continue(dir, GSEQ_AUTO, &res, &err));
    CHECK(out_is(dir, "d.txt", "ls-files", "d.txt"));
}

TEST(test_merge_update_from_default, "merge update from default branch") {
    char bare[1024], dir[1024], other[1024];
    test_bare_repo("mud_origin", bare, sizeof(bare));
    test_repo("mud", true, dir, sizeof(dir));
    test_git(dir, "remote", "add", "origin", bare, nullptr);
    test_git(dir, "push", "-q", "origin", "main", nullptr);
    test_dir("mud_other", other, sizeof(other));
    test_git(other, "clone", "-q", bare, ".", nullptr);
    commit_file(other, "up.txt", "upstream\n", "upstream work");
    test_git(other, "push", "-q", "origin", "main", nullptr);
    test_git(dir, "switch", "-q", "-c", "feature", nullptr);
    commit_file(dir, "feat.txt", "feat\n", "feature work");
    test_git(dir, "fetch", "-q", "origin", nullptr);
    GitOpResult res;
    Err err = {};
    CHECKF(git_merge_update_from_default(dir, "origin", "main", &res, &err), "update: %s", err.msg);
    CHECK(res.outcome == GO_MERGED && test_exists(dir, "up.txt") && test_exists(dir, "feat.txt"));
    CHECK(git_merge_update_from_default(dir, "origin", "main", &res, &err) && res.outcome == GO_UP_TO_DATE);
    CHECK(!git_merge_update_from_default(dir, "origin", "nope", &res, &err));
}
