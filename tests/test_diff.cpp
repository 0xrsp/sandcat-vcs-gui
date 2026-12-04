#include "test.h"
#include "git/diff.h"
#include "git/git.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- helpers ----

static DiffFile parse(const char* text, const DiffOpts* o = nullptr, bool want_ok = true) {
    DiffFile f;
    Err err = {};
    const bool ok = diff_parse(text, strlen(text), o, &f, &err);
    CHECKF(ok == want_ok, "diff_parse returned %d (%s)", ok, err.msg);
    return f;
}

static bool str_is(const DiffFile* f, u32 off, const char* want) { return !strcmp(diff_str(f, off), want); }

static bool line_is(const DiffFile* f, u32 i, u8 kind, u32 old_no, u32 new_no, const char* text) {
    if (i >= f->lines.count) return false;
    const DiffLine* l = &f->lines.data[i];
    return l->kind == kind && l->old_no == old_no && l->new_no == new_no && l->len == strlen(text) &&
           memcmp(diff_str(f, l->text), text, l->len) == 0;
}

// Every line's text lies inside the text buffer.
static bool offsets_sane(const DiffFile* f) {
    if (f->path >= f->text.count + (f->text.count == 0) || f->old_path >= f->text.count + (f->text.count == 0)) return false;
    for (u32 i = 0; i < f->lines.count; ++i) {
        const DiffLine* l = &f->lines.data[i];
        if (l->len && ((u64)l->text + l->len > f->text.count)) return false;
    }
    for (u32 h = 0; h < f->hunks.count; ++h)
        if ((u64)f->hunks.data[h].first_line + f->hunks.data[h].line_count > f->lines.count) return false;
    return true;
}

// ---- parser: canned output ----

static const char k_basic[] =
    "diff --git a/src/a.c b/src/a.c\n"
    "index 83db48f..bf269f4 100644\n"
    "--- a/src/a.c\n"
    "+++ b/src/a.c\n"
    "@@ -1,4 +1,5 @@ int main()\n"
    " line1\n"
    "-line2\n"
    "+line2 changed\n"
    "+inserted\n"
    " line3\n"
    " line4\n"
    "@@ -10 +11 @@\n"
    "-old10\n"
    "+new11\n";

TEST(test_diff_parse_basic, "diff parse: hunks, numbers, section text, omitted counts") {
    DiffFile f = parse(k_basic);
    CHECK(str_is(&f, f.path, "src/a.c"));
    CHECK(f.old_path == f.path);
    CHECK(f.status == DFS_MODIFIED);
    CHECK(f.old_mode == 0100644 && f.new_mode == 0100644);
    CHECK(!f.binary && !f.too_large && !f.submodule);
    CHECK(f.added == 3 && f.removed == 2);
    CHECK(f.hunks.count == 2);
    CHECK(f.lines.count == 10);
    CHECK(line_is(&f, 0, DL_HUNK, 0, 0, "@@ -1,4 +1,5 @@ int main()"));
    CHECK(line_is(&f, 1, DL_CONTEXT, 1, 1, "line1"));
    CHECK(line_is(&f, 2, DL_DEL, 2, 0, "line2"));
    CHECK(line_is(&f, 3, DL_ADD, 0, 2, "line2 changed"));
    CHECK(line_is(&f, 4, DL_ADD, 0, 3, "inserted"));
    CHECK(line_is(&f, 5, DL_CONTEXT, 3, 4, "line3"));
    CHECK(line_is(&f, 6, DL_CONTEXT, 4, 5, "line4"));
    CHECK(line_is(&f, 7, DL_HUNK, 0, 0, "@@ -10 +11 @@"));
    CHECK(line_is(&f, 8, DL_DEL, 10, 0, "old10"));
    CHECK(line_is(&f, 9, DL_ADD, 0, 11, "new11"));
    const DiffHunk& h0 = f.hunks.data[0];
    CHECK(h0.old_start == 1 && h0.old_count == 4 && h0.new_start == 1 && h0.new_count == 5);
    CHECK(h0.first_line == 0 && h0.line_count == 7);
    const DiffHunk& h1 = f.hunks.data[1];
    CHECK(h1.old_start == 10 && h1.old_count == 1 && h1.new_start == 11 && h1.new_count == 1);
    CHECK(h1.first_line == 7 && h1.line_count == 3);
    CHECK(offsets_sane(&f));
    diff_file_free(&f);
}

TEST(test_diff_parse_new_deleted, "diff parse: new / deleted file, no newline, mode change") {
    DiffFile f = parse("diff --git a/new.txt b/new.txt\n"
                       "new file mode 100755\n"
                       "index 0000000..e69de29\n"
                       "--- /dev/null\n"
                       "+++ b/new.txt\n"
                       "@@ -0,0 +1,2 @@\n"
                       "+a\n"
                       "+b\n"
                       "\\ No newline at end of file\n");
    CHECK(f.status == DFS_ADDED && f.new_mode == 0100755 && f.old_mode == 0);
    CHECK(str_is(&f, f.path, "new.txt") && f.old_path == f.path);
    CHECK(f.lines.count == 4);
    CHECK(line_is(&f, 1, DL_ADD, 0, 1, "a"));
    CHECK(line_is(&f, 2, DL_ADD, 0, 2, "b"));
    CHECK(f.lines.count == 4 && f.lines.data[3].kind == DL_NO_NEWLINE);
    diff_file_free(&f);

    f = parse("diff --git a/old.txt b/old.txt\n"
              "deleted file mode 100644\n"
              "index e69de29..0000000\n"
              "--- a/old.txt\n"
              "+++ /dev/null\n"
              "@@ -1 +0,0 @@\n"
              "-gone\n");
    CHECK(f.status == DFS_DELETED && f.old_mode == 0100644);
    CHECK(str_is(&f, f.path, "old.txt"));
    CHECK(line_is(&f, 1, DL_DEL, 1, 0, "gone"));
    CHECK(f.hunks.count == 1 && f.hunks.data[0].new_count == 0 && f.hunks.data[0].old_count == 1);
    diff_file_free(&f);

    f = parse("diff --git a/run.sh b/run.sh\nold mode 100644\nnew mode 100755\n");
    CHECK(f.status == DFS_MODIFIED && f.old_mode == 0100644 && f.new_mode == 0100755);
    CHECK(str_is(&f, f.path, "run.sh") && f.lines.count == 0);
    diff_file_free(&f);

    // "\ No newline" on the old side in the middle of a hunk
    f = parse("diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1 +1,2 @@\n-a\n\\ No newline at end of file\n+a\n+b\n");
    CHECK(f.lines.count == 5);
    CHECK(line_is(&f, 1, DL_DEL, 1, 0, "a"));
    CHECK(f.lines.count == 5 && f.lines.data[2].kind == DL_NO_NEWLINE);
    CHECK(line_is(&f, 3, DL_ADD, 0, 1, "a"));
    CHECK(line_is(&f, 4, DL_ADD, 0, 2, "b"));
    diff_file_free(&f);
}

TEST(test_diff_parse_rename_copy, "diff parse: rename / copy, paths with spaces") {
    DiffFile f = parse("diff --git a/from dir/x.txt b/to dir/y.txt\n"
                       "similarity index 90%\n"
                       "rename from from dir/x.txt\n"
                       "rename to to dir/y.txt\n"
                       "index 1111111..2222222 100644\n"
                       "--- a/from dir/x.txt\t\n"
                       "+++ b/to dir/y.txt\t\n"
                       "@@ -1,2 +1,2 @@\n"
                       " keep\n"
                       "-a\n"
                       "+b\n");
    CHECK(f.status == DFS_RENAMED);
    CHECK(str_is(&f, f.path, "to dir/y.txt"));
    CHECK(str_is(&f, f.old_path, "from dir/x.txt"));
    CHECK(f.added == 1 && f.removed == 1);
    diff_file_free(&f);

    f = parse("diff --git a/a.txt b/b.txt\nsimilarity index 100%\nrename from a.txt\nrename to b.txt\n");
    CHECK(f.status == DFS_RENAMED && str_is(&f, f.path, "b.txt") && str_is(&f, f.old_path, "a.txt") && !f.lines.count);
    diff_file_free(&f);

    f = parse("diff --git a/a.txt b/c.txt\nsimilarity index 100%\ncopy from a.txt\ncopy to c.txt\n");
    CHECK(f.status == DFS_COPIED && str_is(&f, f.path, "c.txt") && str_is(&f, f.old_path, "a.txt"));
    diff_file_free(&f);

    // Header only, same name with spaces (mode change): split in the middle.
    f = parse("diff --git a/my file.sh b/my file.sh\nold mode 100644\nnew mode 100755\n");
    CHECK(str_is(&f, f.path, "my file.sh") && f.old_path == f.path);
    diff_file_free(&f);
}

TEST(test_diff_parse_binary_submodule, "diff parse: binary, GIT binary patch, submodule") {
    DiffFile f = parse("diff --git a/img.png b/img.png\nindex 1111111..2222222 100644\n"
                       "Binary files a/img.png and b/img.png differ\n");
    CHECK(f.binary && f.status == DFS_MODIFIED && str_is(&f, f.path, "img.png") && !f.lines.count);
    diff_file_free(&f);

    f = parse("diff --git a/img.png b/img.png\nnew file mode 100644\nindex 0000000..2222222\n"
              "Binary files /dev/null and b/img.png differ\n");
    CHECK(f.binary && f.status == DFS_ADDED && str_is(&f, f.path, "img.png"));
    diff_file_free(&f);

    f = parse("diff --git a/b.bin b/b.bin\nindex 1111111..2222222 100644\nGIT binary patch\nliteral 12\n"
              "TcmZQzWMXDvWn<;wLCD|xI\n\nliteral 0\nHcmV?d00001\n\n");
    CHECK(f.binary && !f.lines.count);
    diff_file_free(&f);

    f = parse("diff --git a/sub b/sub\nindex 1234567..89abcde 160000\n--- a/sub\n+++ b/sub\n@@ -1 +1 @@\n"
              "-Subproject commit 1234567890123456789012345678901234567890\n"
              "+Subproject commit 89abcde890123456789012345678901234567890\n");
    CHECK(f.submodule && f.old_mode == 0160000 && f.new_mode == 0160000);
    CHECK(f.lines.count == 3 && f.added == 1 && f.removed == 1);
    diff_file_free(&f);

    f = parse("diff --git a/sub b/sub\nnew file mode 160000\nindex 0000000..89abcde\n--- /dev/null\n+++ b/sub\n"
              "@@ -0,0 +1 @@\n+Subproject commit 89abcde890123456789012345678901234567890\n");
    CHECK(f.submodule && f.status == DFS_ADDED);
    diff_file_free(&f);
}

TEST(test_diff_parse_quoted_bytes, "diff parse: quoted paths, CRLF, invalid UTF-8, blank context") {
    DiffFile f = parse("diff --git \"a/\\303\\244 \\\"q\\\".txt\" \"b/\\303\\244 \\\"q\\\".txt\"\n"
                       "new file mode 100644\n"
                       "--- /dev/null\n"
                       "+++ \"b/\\303\\244 \\\"q\\\".txt\"\n"
                       "@@ -0,0 +1 @@\n"
                       "+x\n");
    CHECK(str_is(&f, f.path, "\xc3\xa4 \"q\".txt"));
    diff_file_free(&f);

    f = parse("diff --git \"a/t\\tab.bin\" \"b/t\\tab.bin\"\nnew file mode 100644\n"
              "Binary files /dev/null and \"b/t\\tab.bin\" differ\n");
    CHECK(str_is(&f, f.path, "t\tab.bin") && f.binary);
    diff_file_free(&f);

    // Unquoted a, quoted b (rename to a name that needs quoting).
    f = parse("diff --git a/plain.txt \"b/new\\nline.txt\"\nsimilarity index 100%\nrename from plain.txt\n"
              "rename to \"new\\nline.txt\"\n");
    CHECK(str_is(&f, f.path, "new\nline.txt") && str_is(&f, f.old_path, "plain.txt"));
    diff_file_free(&f);

    f = parse("diff --git a/w.txt b/w.txt\n--- a/w.txt\n+++ b/w.txt\n@@ -1,2 +1,2 @@\n-a\r\n+\xff\xfe\x80\r\n b\r\n");
    CHECK(line_is(&f, 1, DL_DEL, 1, 0, "a\r"));
    CHECK(line_is(&f, 2, DL_ADD, 0, 1, "\xff\xfe\x80\r"));
    CHECK(line_is(&f, 3, DL_CONTEXT, 2, 2, "b\r"));
    diff_file_free(&f);

    // diff.suppressBlankEmpty: an empty line is an empty context line.
    f = parse("diff --git a/e b/e\n--- a/e\n+++ b/e\n@@ -1,3 +1,3 @@\n a\n\n-b\n+c\n");
    CHECK(line_is(&f, 2, DL_CONTEXT, 2, 2, ""));
    CHECK(line_is(&f, 4, DL_ADD, 0, 3, "c"));
    diff_file_free(&f);

    // A NUL byte inside a line is kept (length, not strlen).
    const char nul_diff[] = "diff --git a/z b/z\n--- a/z\n+++ b/z\n@@ -1 +1 @@\n-a\n+b\0c\n";
    Err err;
    CHECK(diff_parse(nul_diff, sizeof(nul_diff) - 1, nullptr, &f, &err));
    CHECK(f.lines.count == 3 && f.lines.data[2].len == 3 && memcmp(diff_str(&f, f.lines.data[2].text), "b\0c", 3) == 0);
    diff_file_free(&f);
}

TEST(test_diff_parse_limits, "diff parse: too_large by lines / bytes") {
    DiffOpts o = {};
    o.max_lines = 3;
    DiffFile f = parse(k_basic, &o);
    CHECK(f.too_large && f.lines.count == 0 && f.hunks.count == 0);
    CHECK(f.added == 3 && f.removed == 2);
    CHECK(str_is(&f, f.path, "src/a.c"));
    diff_file_free(&f);
    o = {};
    o.max_bytes = 40;
    f = parse(k_basic, &o);
    CHECK(f.too_large && f.lines.count == 0 && str_is(&f, f.path, "src/a.c"));
    diff_file_free(&f);
    o.max_bytes = 100000;
    o.max_lines = 100;
    f = parse(k_basic, &o);
    CHECK(!f.too_large && f.lines.count == 10);
    diff_file_free(&f);
}

TEST(test_diff_parse_malformed, "diff parse: malformed / truncated input never crashes") {
    DiffFile f = parse("", nullptr, true);
    CHECK(f.lines.count == 0 && str_is(&f, f.path, ""));
    diff_file_free(&f);
    f = parse("--- a/x\n+++ b/x\n@@ -1 +1 @@\n-a\n+b\n");     // no diff --git header
    CHECK(str_is(&f, f.path, "x") && f.lines.count == 3);
    diff_file_free(&f);
    f = parse("diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -x +1 @@\n-a\n", nullptr, false);
    diff_file_free(&f);
    f = parse("diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,2 +1,2 @@\n a\n?? junk\n", nullptr, false);
    CHECK(f.lines.count == 2);
    diff_file_free(&f);
    f = parse("diff --git a/x b/x\n@@ -1,4294967295 +1,4294967295 @@\n a\n", nullptr, false);
    diff_file_free(&f);
    f = parse("diff --git a/x b/x\n@@ -99999999999 +1 @@\n", nullptr, false);
    diff_file_free(&f);
    f = parse("diff --git a/x b/x\n@@@ -1 -1 +1 @@@\n", nullptr, false);
    diff_file_free(&f);
    f = parse("diff --git \"a/unterminated\n", nullptr, true);
    diff_file_free(&f);

    // Every prefix of a valid diff, and byte mutations: parse must return (either way) with sane offsets.
    const u32 n = (u32)strlen(k_basic);
    Err err;
    for (u32 len = 0; len <= n; ++len) {
        diff_parse(k_basic, len, nullptr, &f, &err);
        CHECKF(offsets_sane(&f), "prefix %u", len);
        diff_file_free(&f);
    }
    char buf[sizeof(k_basic)];
    u32 seed = 12345;
    for (u32 iter = 0; iter < 3000; ++iter) {
        memcpy(buf, k_basic, n);
        for (u32 k = 0; k < 4; ++k) {
            seed = seed * 1664525u + 1013904223u;
            const u32 pos = (seed >> 8) % n;
            seed = seed * 1664525u + 1013904223u;
            static const char pool[] = "@ +-\\\n\"0123,9diff --git a/";
            buf[pos] = (seed >> 24) & 1 ? pool[(seed >> 9) % (sizeof(pool) - 1)] : (char)(seed >> 16);
        }
        diff_parse(buf, n, nullptr, &f, &err);
        CHECKF(offsets_sane(&f), "mutation %u", iter);
        diff_file_free(&f);
        DiffSet s;
        diff_parse_all(buf, n, nullptr, &s, &err);
        for (u32 i = 0; i < s.files.count; ++i) CHECK(offsets_sane(&s.files.data[i]));
        diff_set_free(&s);
    }
}

TEST(test_diff_parse_all, "diff parse: whole output with several files") {
    const char text[] =
        "commit 0123456789012345678901234567890123456789\n"
        "Author: A <a@example.com>\n"
        "\n"
        "    diff --git in a message is not a header\n"
        "\n"
        "diff --git a/a.txt b/a.txt\n--- a/a.txt\n+++ b/a.txt\n@@ -1 +1 @@\n-a\n+b\n"
        "diff --git a/b.bin b/b.bin\nBinary files a/b.bin and b/b.bin differ\n"
        "diff --git a/c.txt b/c.txt\ndeleted file mode 100644\n--- a/c.txt\n+++ /dev/null\n@@ -1 +0,0 @@\n-c\n";
    DiffSet s;
    Err err;
    CHECK(diff_parse_all(text, sizeof(text) - 1, nullptr, &s, &err));
    CHECK(s.files.count == 3);
    if (s.files.count == 3) {
        CHECK(str_is(&s.files.data[0], s.files.data[0].path, "a.txt") && s.files.data[0].lines.count == 3);
        CHECK(s.files.data[1].binary && str_is(&s.files.data[1], s.files.data[1].path, "b.bin"));
        CHECK(s.files.data[2].status == DFS_DELETED && str_is(&s.files.data[2], s.files.data[2].path, "c.txt"));
    }
    diff_set_free(&s);
    // diff_parse takes the first file only.
    DiffFile f = parse(text);
    CHECK(str_is(&f, f.path, "a.txt") && f.lines.count == 3);
    diff_file_free(&f);
}

// ---- runners against real git ----

TEST(test_diff_run_worktree, "diff run: working tree vs HEAD, no changes, -w, -U, rename") {
    char dir[1024];
    test_repo("diff_worktree", true, dir, sizeof(dir));
    test_write(dir, "a.txt", "one\ntwo\nthree\nfour\nfive\nsix\nseven\n");
    test_write(dir, "\xc3\xa4 b.txt", "x\n");
    test_git(dir, "add", ".", nullptr);
    test_git(dir, "commit", "-q", "-m", "files", nullptr);
    test_write(dir, "a.txt", "one\ntwo  \nthree\nFOUR\nfive\nsix\nseven\n");
    test_write(dir, "\xc3\xa4 b.txt", "y\n");

    DiffFile f;
    Err err = {};
    CHECKF(git_diff_worktree(dir, "a.txt", nullptr, nullptr, &f, &err), "%s", err.msg);
    CHECK(str_is(&f, f.path, "a.txt") && f.status == DFS_MODIFIED);
    CHECK(f.added == 2 && f.removed == 2 && f.hunks.count == 1);
    diff_file_free(&f);

    DiffOpts o = {};
    o.context = -1;
    o.ignore_whitespace = true;
    CHECKF(git_diff_worktree(dir, "a.txt", nullptr, &o, &f, &err), "%s", err.msg);
    CHECK(f.added == 1 && f.removed == 1);
    diff_file_free(&f);

    o = {};
    o.context = 0;
    CHECK(git_diff_worktree(dir, "a.txt", nullptr, &o, &f, &err));
    CHECK(f.hunks.count == 2);
    for (u32 i = 0; i < f.lines.count; ++i) CHECK(f.lines.data[i].kind != DL_CONTEXT);
    diff_file_free(&f);

    CHECKF(git_diff_worktree(dir, "\xc3\xa4 b.txt", nullptr, nullptr, &f, &err), "%s", err.msg);
    CHECK(str_is(&f, f.path, "\xc3\xa4 b.txt") && f.added == 1);
    diff_file_free(&f);

    // No changes: empty diff with the path.
    CHECK(git_diff_worktree(dir, "README.md", nullptr, nullptr, &f, &err));
    CHECK(str_is(&f, f.path, "README.md") && f.lines.count == 0 && f.hunks.count == 0);
    diff_file_free(&f);

    // Staged rename + modification: one renamed file.
    test_git(dir, "mv", "a.txt", "moved.txt", nullptr);
    test_write(dir, "moved.txt", "one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\n");
    CHECKF(git_diff_worktree(dir, "moved.txt", "a.txt", nullptr, &f, &err), "%s", err.msg);
    CHECK(f.status == DFS_RENAMED && str_is(&f, f.path, "moved.txt") && str_is(&f, f.old_path, "a.txt"));
    CHECK(f.added == 1 && f.removed == 0);
    diff_file_free(&f);

    // Limits: a big file is too_large without parsing.
    o = {};
    o.context = -1;
    o.max_bytes = 4;
    CHECK(git_diff_worktree(dir, "moved.txt", "a.txt", &o, &f, &err));
    CHECK(f.too_large && f.lines.count == 0 && str_is(&f, f.path, "moved.txt"));
    diff_file_free(&f);

    CHECK(!git_diff_worktree(dir, "../outside.txt", nullptr, nullptr, &f, &err));
    diff_file_free(&f);
}

TEST(test_diff_run_unborn_untracked, "diff run: unborn HEAD, untracked files") {
    char dir[1024];
    test_repo("diff_unborn", false, dir, sizeof(dir));
    test_write(dir, "staged.txt", "a\nb\n");
    test_git(dir, "add", "staged.txt", nullptr);
    DiffFile f;
    Err err = {};
    CHECKF(git_diff_worktree(dir, "staged.txt", nullptr, nullptr, &f, &err), "%s", err.msg);
    CHECK(f.status == DFS_ADDED && f.added == 2 && str_is(&f, f.path, "staged.txt"));
    diff_file_free(&f);

    test_write(dir, "new file.txt", "x\ny");
    CHECKF(git_diff_untracked(dir, "new file.txt", nullptr, &f, &err), "%s", err.msg);
    CHECK(f.status == DFS_UNTRACKED && f.added == 2 && str_is(&f, f.path, "new file.txt"));
    CHECK(f.lines.count == 4 && f.lines.data[3].kind == DL_NO_NEWLINE);
    diff_file_free(&f);

    test_write(dir, "sub/empty.txt", "");
    CHECKF(git_diff_untracked(dir, "sub/empty.txt", nullptr, &f, &err), "%s", err.msg);
    CHECK(f.status == DFS_UNTRACKED && f.lines.count == 0 && str_is(&f, f.path, "sub/empty.txt"));
    diff_file_free(&f);

    const u8 bin[] = { 'P', 'N', 'G', 0, 1, 2, 3 };
    test_write_bytes(dir, "img.png", bin, sizeof(bin));
    CHECK(git_diff_untracked(dir, "img.png", nullptr, &f, &err));
    CHECK(f.binary && f.status == DFS_UNTRACKED);
    diff_file_free(&f);

    CHECK(!git_diff_untracked(dir, "missing.txt", nullptr, &f, &err));
    diff_file_free(&f);
}

TEST(test_diff_run_commits, "diff run: commit file (root, normal, merge), two revs, whole commit") {
    char dir[1024];
    test_repo("diff_commits", true, dir, sizeof(dir));
    Vec<char> root = {}, second = {}, merge = {};
    test_git_out(dir, &root, "rev-parse", "HEAD", nullptr);
    DiffFile f;
    Err err = {};
    CHECKF(git_diff_commit(dir, root.data, "README.md", nullptr, nullptr, &f, &err), "%s", err.msg);
    CHECK(f.status == DFS_ADDED && f.added == 1 && line_is(&f, 1, DL_ADD, 0, 1, "# test"));
    diff_file_free(&f);

    test_write(dir, "README.md", "# test\nmore\n");
    test_git(dir, "commit", "-q", "-am", "second", nullptr);
    test_git_out(dir, &second, "rev-parse", "HEAD", nullptr);
    CHECK(git_diff_commit(dir, second.data, "README.md", nullptr, nullptr, &f, &err));
    CHECK(f.status == DFS_MODIFIED && f.added == 1 && f.removed == 0);
    diff_file_free(&f);
    CHECK(git_diff_revs(dir, root.data, second.data, "README.md", nullptr, nullptr, &f, &err));
    CHECK(f.added == 1);
    diff_file_free(&f);
    CHECK(git_diff_revs(dir, nullptr, second.data, "README.md", nullptr, nullptr, &f, &err));
    CHECK(f.status == DFS_ADDED && f.added == 2);
    diff_file_free(&f);

    // Merge: the side branch's change shows against the first parent only.
    test_git(dir, "switch", "-q", "-c", "side", nullptr);
    test_write(dir, "side.txt", "side\n");
    test_git(dir, "add", "side.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "side", nullptr);
    test_git(dir, "switch", "-q", "main", nullptr);
    test_write(dir, "main.txt", "main\n");
    test_git(dir, "add", "main.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "main", nullptr);
    test_git(dir, "merge", "-q", "--no-ff", "-m", "merge", "side", nullptr);
    test_git_out(dir, &merge, "rev-parse", "HEAD", nullptr);
    CHECK(git_diff_commit(dir, merge.data, "side.txt", nullptr, nullptr, &f, &err));
    CHECK(f.status == DFS_ADDED && f.added == 1);
    diff_file_free(&f);
    CHECK(git_diff_commit(dir, merge.data, "main.txt", nullptr, nullptr, &f, &err));
    CHECK(f.lines.count == 0);
    diff_file_free(&f);
    DiffSet s;
    CHECKF(git_diff_revs_all(dir, merge.data, nullptr, nullptr, &s, &err), "%s", err.msg);
    CHECK(s.files.count == 1 && s.files.count && str_is(&s.files.data[0], s.files.data[0].path, "side.txt"));
    diff_set_free(&s);
    CHECK(git_diff_revs_all(dir, root.data, nullptr, nullptr, &s, &err));
    CHECK(s.files.count == 1);
    diff_set_free(&s);
    CHECK(git_diff_revs_all(dir, root.data, "HEAD", nullptr, &s, &err));
    CHECK(s.files.count == 3);
    diff_set_free(&s);

    CHECK(!git_diff_commit(dir, "--output=x", "README.md", nullptr, nullptr, &f, &err));
    diff_file_free(&f);
    CHECK(!git_diff_commit(dir, "nosuchrev", "README.md", nullptr, nullptr, &f, &err));
    diff_file_free(&f);
    vec_free(&root);
    vec_free(&second);
    vec_free(&merge);
}

TEST(test_diff_run_bytes, "diff run: blob and working-tree bytes, empty tree") {
    char dir[1024];
    test_repo("diff_bytes", true, dir, sizeof(dir));
    const u8 bin[] = { 0x89, 'P', 'N', 'G', 0, 0xff, '\r', '\n', 7 };
    test_write_bytes(dir, "img/a.png", bin, sizeof(bin));
    test_git(dir, "add", ".", nullptr);
    test_git(dir, "commit", "-q", "-m", "img", nullptr);
    Vec<u8> b = {};
    Err err = {};
    CHECKF(git_blob_bytes(dir, "HEAD", "img/a.png", 0, &b, &err), "%s", err.msg);
    CHECK(b.count == sizeof(bin) && memcmp(b.data, bin, sizeof(bin)) == 0);
    vec_free(&b);
    CHECK(!git_blob_bytes(dir, "HEAD", "img/a.png", 4, &b, &err));
    vec_free(&b);
    CHECK(!git_blob_bytes(dir, "HEAD", "img/missing.png", 0, &b, &err));
    vec_free(&b);
    CHECK(git_worktree_bytes(dir, "img/a.png", 0, &b, &err));
    CHECK(b.count == sizeof(bin) && memcmp(b.data, bin, sizeof(bin)) == 0);
    vec_free(&b);
    CHECK(!git_worktree_bytes(dir, "img/a.png", 3, &b, &err));
    vec_free(&b);

    char tree[80];
    CHECK(diff_empty_tree(dir, tree, sizeof(tree), &err));
    CHECK(!strcmp(tree, "4b825dc642cb6eb9a060e54bf8d69288fbee4904"));
    char d256[1024];
    test_dir("diff_sha256", d256, sizeof(d256));
    test_git(d256, "init", "-q", "--object-format=sha256", nullptr);
    CHECK(diff_empty_tree(d256, tree, sizeof(tree), &err));
    CHECK(!strcmp(tree, "6ef19b41225c5369f1c104d45d8d85efa9b057b53b14b4b9b939dd74decc5321"));
    CHECK(diff_head_unborn(d256) && !diff_head_unborn(dir));
    CHECK(diff_path_ok("a/b c.txt") && !diff_path_ok("../x") && !diff_path_ok("a/../x") && !diff_path_ok("C:x") &&
          !diff_path_ok("/abs") && !diff_path_ok(""));
    CHECK(diff_rev_ok("HEAD~1") && !diff_rev_ok("-x") && !diff_rev_ok(""));
}

TEST(test_diff_run_stream_limit, "diff run: max_bytes stops git while reading (commit, revs, worktree)") {
    char dir[1024];
    test_repo("diff_stream", true, dir, sizeof(dir));
    // ~3 MB of distinct lines: the diff text is larger than the file.
    const u32 lines = 60000;
    char* big = (char*)malloc((size_t)lines * 64);
    u32 n = 0;
    for (u32 i = 0; i < lines; ++i) n += (u32)snprintf(big + n, 64, "line %u of a large generated file\n", i);
    big[n] = 0;
    test_write(dir, "big.txt", big);
    test_git(dir, "add", "big.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "big", nullptr);
    free(big);
    DiffOpts o = {};
    o.context = -1;
    o.max_bytes = 64 * 1024;
    DiffFile f;
    Err err = {};
    CHECKF(git_diff_commit(dir, "HEAD", "big.txt", nullptr, &o, &f, &err), "%s", err.msg);
    CHECK(f.too_large && f.lines.count == 0 && f.hunks.count == 0 && str_is(&f, f.path, "big.txt"));
    diff_file_free(&f);
    CHECKF(git_diff_revs(dir, "HEAD~1", "HEAD", "big.txt", nullptr, &o, &f, &err), "%s", err.msg);
    CHECK(f.too_large && f.lines.count == 0 && str_is(&f, f.path, "big.txt"));
    diff_file_free(&f);
    // Working tree: the file itself is small now, HEAD's version is big (deleted lines).
    test_write(dir, "big.txt", "small\n");
    CHECKF(git_diff_worktree(dir, "big.txt", nullptr, &o, &f, &err), "%s", err.msg);
    CHECK(f.too_large && f.lines.count == 0);
    diff_file_free(&f);
    // Under the limit: parsed as usual.
    o.max_bytes = 16u << 20;
    CHECK(git_diff_commit(dir, "HEAD", "big.txt", nullptr, &o, &f, &err));
    CHECK(!f.too_large && f.status == DFS_ADDED && f.added == lines);
    diff_file_free(&f);
}
