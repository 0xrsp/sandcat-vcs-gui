#include "test.h"
#include "core/file.h"
#include "git/commit.h"
#include "git/git.h"
#include "git/index.h"
#include <windows.h>
#include <string.h>

static void delete_file(const char* dir, const char* rel) {
    char p[2048];
    test_path(dir, rel, p, sizeof(p));
    wchar_t w[2048];
    wide_from_utf8(w, ARRAY_COUNT(w), p);
    DeleteFileW(w);
}

static bool out_is(const char* dir, const char* want, const char* a0, const char* a1 = nullptr, const char* a2 = nullptr,
                   const char* a3 = nullptr, const char* a4 = nullptr) {
    Vec<char> out = {};
    test_git_out(dir, &out, a0, a1, a2, a3, a4, nullptr);
    const bool ok = out.data && !strcmp(out.data, want);
    if (!ok) CHECKF(false, "git %s %s: got [%s], want [%s]", a0, a1 ? a1 : "", out.data ? out.data : "", want);
    vec_free(&out);
    return ok;
}

static bool file_is(const char* dir, const char* rel, const char* want) {
    Vec<char> v = {};
    const bool exists = test_read(dir, rel, &v);
    const bool ok = exists && v.count == strlen(want) && !memcmp(v.data, want, v.count);
    if (!ok) CHECKF(false, "%s: got [%s], want [%s]", rel, exists ? v.data : "(missing)", want);
    vec_free(&v);
    return ok;
}

TEST(test_index_stage_unstage, "index: stage / unstage whole files (literal paths, deletions, unborn)") {
    char dir[1024];
    test_repo("idx_stage", true, dir, sizeof(dir));
    test_write(dir, "x.txt", "x\n");
    test_write(dir, "[x].txt", "bracket\n");
    test_write(dir, "sp ace.txt", "s\n");
    Err err = {};
    const char* one[] = { "[x].txt" };
    CHECKF(git_stage_paths(dir, one, 1, &err), "%s", err.msg);
    out_is(dir, "[x].txt", "diff", "--cached", "--name-only");       // the glob [x] would also match x.txt
    const char* two[] = { "sp ace.txt", "x.txt" };
    CHECK(git_stage_paths(dir, two, 2, &err));
    out_is(dir, "[x].txt\nsp ace.txt\nx.txt", "diff", "--cached", "--name-only");
    CHECK(git_unstage_paths(dir, one, 1, &err));
    out_is(dir, "sp ace.txt\nx.txt", "diff", "--cached", "--name-only");
    CHECK(git_stage_paths(dir, nullptr, 0, &err));                      // no paths: nothing (not "everything")
    out_is(dir, "sp ace.txt\nx.txt", "diff", "--cached", "--name-only");
    CHECK(git_unstage_paths(dir, two, 2, &err));
    out_is(dir, "", "diff", "--cached", "--name-only");

    // Deletion
    const char* readme[] = { "README.md" };
    delete_file(dir, "README.md");
    CHECK(git_stage_paths(dir, readme, 1, &err));
    out_is(dir, "D\tREADME.md", "diff", "--cached", "--name-status");
    CHECK(git_unstage_paths(dir, readme, 1, &err));
    out_is(dir, "", "diff", "--cached", "--name-status");

    const char* bad[] = { "../escape.txt" };
    CHECK(!git_stage_paths(dir, bad, 1, &err));

    char un[1024];
    test_repo("idx_unborn", false, un, sizeof(un));
    test_write(un, "a.txt", "a\n");
    test_git(un, "add", "a.txt", nullptr);
    const char* a[] = { "a.txt" };
    CHECKF(git_unstage_paths(un, a, 1, &err), "%s", err.msg);
    out_is(un, "", "ls-files");
}

TEST(test_index_prepare_commit, "index: prepare index for commit (all / partial / none / new / deleted)") {
    char dir[1024];
    test_repo("idx_prepare", true, dir, sizeof(dir));
    test_write(dir, "a.txt", "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n");
    test_write(dir, "b.txt", "b\n");
    test_write(dir, "c.txt", "c\n");
    test_write(dir, "d.txt", "d\n");
    test_git(dir, "add", ".", nullptr);
    test_git(dir, "commit", "-q", "-m", "base", nullptr);

    test_write(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\n9\n10\nELEVEN\n12\n");
    test_write(dir, "b.txt", "b changed\n");
    test_write(dir, "c.txt", "c changed\n");
    test_git(dir, "add", "c.txt", nullptr);        // staged before, but not selected: must not be committed
    delete_file(dir, "d.txt");
    test_write(dir, "n.txt", "n1\nn2\nn3\n");

    Err err = {};
    DiffFile fa, fn;
    CHECK(git_diff_worktree(dir, "a.txt", nullptr, nullptr, &fa, &err));
    CHECK(git_diff_untracked(dir, "n.txt", nullptr, &fn, &err));
    CHECK(fa.hunks.count == 2);
    DiffSelection sa = {}, sn = {};
    diff_sel_init(&sa, &fa, false);
    diff_sel_toggle_hunk(&sa, &fa, 0);              // only the first hunk of a.txt
    diff_sel_init(&sn, &fn, false);
    diff_sel_set(&sn, &fn, 1, true);                // n1
    diff_sel_set(&sn, &fn, 3, true);                // n3
    const GitIndexEntry files[] = {
        { "a.txt", nullptr, &fa, &sa, DSS_PARTIAL },
        { "b.txt", nullptr, nullptr, nullptr, DSS_ALL },
        { "c.txt", nullptr, nullptr, nullptr, DSS_NONE },
        { "d.txt", nullptr, nullptr, nullptr, DSS_ALL },
        { "n.txt", nullptr, &fn, &sn, DSS_PARTIAL },
    };
    CHECKF(git_index_prepare_commit(dir, files, ARRAY_COUNT(files), &err), "%s", err.msg);
    out_is(dir, "M\ta.txt\nM\tb.txt\nD\td.txt\nA\tn.txt", "diff", "--cached", "--name-status");
    GitCommitOpts o = {};
    o.message = "partial commit";
    GitCommitResult res;
    CHECKF(git_commit_create(dir, &o, &res, &err), "%s", err.msg);
    out_is(dir, "1\nTWO\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12", "show", "HEAD:a.txt");
    out_is(dir, "b changed", "show", "HEAD:b.txt");
    out_is(dir, "c", "show", "HEAD:c.txt");
    out_is(dir, "n1\nn3", "show", "HEAD:n.txt");
    out_is(dir, "README.md\na.txt\nb.txt\nc.txt\nn.txt", "ls-tree", "--name-only", "HEAD");
    // The working tree still has everything.
    file_is(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\n9\n10\nELEVEN\n12\n");
    file_is(dir, "n.txt", "n1\nn2\nn3\n");
    file_is(dir, "c.txt", "c changed\n");

    // A partial entry without a diff is refused.
    const GitIndexEntry bad[] = { { "a.txt", nullptr, nullptr, nullptr, DSS_PARTIAL } };
    CHECK(!git_index_prepare_commit(dir, bad, 1, &err));
    diff_sel_free(&sa);
    diff_sel_free(&sn);
    diff_file_free(&fa);
    diff_file_free(&fn);
}

TEST(test_index_apply_patch, "index: apply a patch to the index / working tree") {
    char dir[1024];
    test_repo("idx_apply", true, dir, sizeof(dir));
    const char patch[] = "diff --git a/README.md b/README.md\n--- a/README.md\n+++ b/README.md\n@@ -1 +1,2 @@\n # test\n+added\n";
    Err err = {};
    CHECKF(git_index_apply_patch(dir, patch, sizeof(patch) - 1, &err), "%s", err.msg);
    out_is(dir, "# test\nadded", "show", ":README.md");
    file_is(dir, "README.md", "# test\n");
    CHECK(git_index_apply_patch(dir, "", 0, &err));
    CHECK(!git_index_apply_patch(dir, "garbage\n", 8, &err));
    CHECK(git_worktree_apply_patch(dir, patch, sizeof(patch) - 1, false, &err));
    file_is(dir, "README.md", "# test\nadded\n");
    CHECK(git_worktree_apply_patch(dir, patch, sizeof(patch) - 1, true, &err));
    file_is(dir, "README.md", "# test\n");
    CHECK(!git_worktree_apply_patch(dir, patch, sizeof(patch) - 1, true, &err));     // doesn't apply twice
    CHECK(err.msg[0] != 0);
}

TEST(test_index_discard_files, "index: discard whole files (restore, Recycle Bin, renames)") {
    char dir[1024];
    test_repo("idx_discard", true, dir, sizeof(dir));
    test_write(dir, "m.txt", "m\n");
    test_write(dir, "del.txt", "del\n");
    test_write(dir, "r.txt", "r1\nr2\nr3\nr4\nr5\n");
    test_git(dir, "add", ".", nullptr);
    test_git(dir, "commit", "-q", "-m", "base", nullptr);

    test_write(dir, "m.txt", "m staged\n");
    test_git(dir, "add", "m.txt", nullptr);
    test_write(dir, "m.txt", "m staged and more\n");
    delete_file(dir, "del.txt");
    test_write(dir, "dir/u.txt", "untracked\n");
    test_write(dir, "add.txt", "added\n");
    test_git(dir, "add", "add.txt", nullptr);
    test_git(dir, "mv", "r.txt", "r2.txt", nullptr);
    test_write(dir, "r2.txt", "r1\nr2\nr3\nr4\nr5\nr6\n");

    const GitDiscardFile files[] = {
        { "m.txt", nullptr, DFS_MODIFIED },
        { "del.txt", nullptr, DFS_DELETED },
        { "dir/u.txt", nullptr, DFS_UNTRACKED },
        { "add.txt", nullptr, DFS_ADDED },
        { "r2.txt", "r.txt", DFS_RENAMED },
    };
    Err err = {};
    CHECKF(git_discard_files(dir, files, ARRAY_COUNT(files), &err), "%s", err.msg);
    file_is(dir, "m.txt", "m\n");
    file_is(dir, "del.txt", "del\n");
    file_is(dir, "r.txt", "r1\nr2\nr3\nr4\nr5\n");
    CHECK(!test_exists(dir, "dir/u.txt"));
    CHECK(!test_exists(dir, "add.txt"));
    CHECK(!test_exists(dir, "r2.txt"));
    out_is(dir, "", "status", "--porcelain");

    // Missing files are skipped by the Recycle Bin step; bad paths are refused before anything happens.
    const char* gone[] = { "no/such/file.txt" };
    CHECK(git_recycle_paths(dir, gone, 1, &err));
    const GitDiscardFile bad[] = { { "../outside.txt", nullptr, DFS_UNTRACKED } };
    CHECK(!git_discard_files(dir, bad, 1, &err));
}

TEST(test_index_discard_lines, "index: discard selected lines") {
    char dir[1024];
    test_repo("idx_discard_lines", true, dir, sizeof(dir));
    test_write(dir, "f.txt", "a\nb\nc\nd\ne\nf\ng\nh\ni\nj\n");
    test_git(dir, "add", ".", nullptr);
    test_git(dir, "commit", "-q", "-m", "base", nullptr);
    test_write(dir, "f.txt", "a\nB\nc\nd\ne\nf\ng\nh\nI\nj\nk\n");
    DiffFile f;
    Err err = {};
    CHECK(git_diff_worktree(dir, "f.txt", nullptr, nullptr, &f, &err));
    DiffSelection s = {};
    diff_sel_init(&s, &f, false);
    for (u32 i = 0; i < f.lines.count; ++i)     // discard the "k" addition and the "b" -> "B" change
        if (f.lines.data[i].kind != DL_CONTEXT && f.lines.data[i].kind != DL_HUNK) {
            const char* t = diff_str(&f, f.lines.data[i].text);
            if (!strcmp(t, "k") || !strcmp(t, "b") || !strcmp(t, "B")) diff_sel_set(&s, &f, i, true);
        }
    CHECKF(git_discard_lines(dir, &f, &s, &err), "%s", err.msg);
    file_is(dir, "f.txt", "a\nb\nc\nd\ne\nf\ng\nh\nI\nj\n");
    // The diff is stale now: applying it again fails cleanly.
    CHECK(!git_discard_lines(dir, &f, &s, &err));
    diff_sel_free(&s);
    diff_file_free(&f);
}

TEST(test_index_gitignore, "index: .gitignore append + pattern for a path") {
    char dir[1024];
    test_repo("idx_ignore", false, dir, sizeof(dir));
    Err err = {};
    const char* pats[] = { "*.log", "build/", "*.log" };
    CHECK(git_ignore_append(dir, pats, 3, &err));
    file_is(dir, ".gitignore", "*.log\nbuild/\n");
    CHECK(git_ignore_append(dir, pats, 2, &err));
    file_is(dir, ".gitignore", "*.log\nbuild/\n");

    test_write(dir, ".gitignore", "a");
    const char* b[] = { "b" };
    CHECK(git_ignore_append(dir, b, 1, &err));
    file_is(dir, ".gitignore", "a\nb\n");
    test_write(dir, ".gitignore", "x");
    const char* x[] = { "x" };
    CHECK(git_ignore_append(dir, x, 1, &err));
    file_is(dir, ".gitignore", "x");
    test_write(dir, ".gitignore", "a\r\n");
    const char* c[] = { "c" };
    CHECK(git_ignore_append(dir, c, 1, &err));
    file_is(dir, ".gitignore", "a\r\nc\r\n");

    char pat[256];
    CHECK(git_ignore_pattern_for_path("dir/a[1].txt", pat, sizeof(pat)) && !strcmp(pat, "/dir/a\\[1].txt"));
    CHECK(git_ignore_pattern_for_path("#x", pat, sizeof(pat)) && !strcmp(pat, "/#x"));
    CHECK(git_ignore_pattern_for_path("t  ", pat, sizeof(pat)) && !strcmp(pat, "/t\\ \\ "));
    CHECK(!git_ignore_pattern_for_path("long name", pat, 4));

    // git agrees: the pattern ignores exactly that file.
    test_write(dir, ".gitignore", "");
    test_write(dir, "dir/a[1].txt", "1");
    test_write(dir, "dir/a1.txt", "1");
    CHECK(git_ignore_pattern_for_path("dir/a[1].txt", pat, sizeof(pat)));
    const char* one[] = { pat };
    CHECK(git_ignore_append(dir, one, 1, &err));
    out_is(dir, "?? .gitignore\n?? dir/a1.txt", "status", "--porcelain", "--untracked-files=all");
}
