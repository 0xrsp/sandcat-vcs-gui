#include "test.h"
#include "git/status.h"
#include <string.h>

#define LIT(s) s, (u32)(sizeof(s) - 1)

static const GitStatusEntry* find_entry(const GitStatus* st, const char* path) {
    for (u32 i = 0; i < st->entries.count; ++i)
        if (!strcmp(git_status_str(st, st->entries.data[i].path), path)) return &st->entries.data[i];
    return nullptr;
}

static const char CANNED[] =
    "# branch.oid 1111111111111111111111111111111111111111\0"
    "# branch.head feature/x\0"
    "# branch.upstream origin/feature/x\0"
    "# branch.ab +2 -3\0"
    "# stash 1\0"
    "1 .M N... 100644 100644 100644 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa src/a b.c\0"
    "1 A. N... 000000 100755 100755 0000000000000000000000000000000000000000 bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb run.sh\0"
    "2 R. N... 100644 100644 100644 cccccccccccccccccccccccccccccccccccccccc cccccccccccccccccccccccccccccccccccccccc R87 new name.txt\0old name.txt\0"
    "2 C. N... 100644 100644 100644 cccccccccccccccccccccccccccccccccccccccc cccccccccccccccccccccccccccccccccccccccc C100 copy.txt\0orig.txt\0"
    "u UU N... 100644 100644 100644 100644 1111111111111111111111111111111111111111 2222222222222222222222222222222222222222 3333333333333333333333333333333333333333 conflict.txt\0"
    "u DU N... 100644 000000 100644 100644 1111111111111111111111111111111111111111 0000000000000000000000000000000000000000 3333333333333333333333333333333333333333 gone by us.txt\0"
    "1 .M SCMU 160000 160000 160000 dddddddddddddddddddddddddddddddddddddddd dddddddddddddddddddddddddddddddddddddddd libs/sub\0"
    "? d\xc3\xbcr/\xe2\x9c\x93 file.txt\0"
    "? line\nbreak.txt\0"
    "! build/out.o\0";

TEST(test_status_parse_canned, "status: parse canned porcelain v2") {
    GitStatus st;
    Err err;
    CHECKF(git_status_parse(LIT(CANNED), &st, &err), "%s", err.msg);
    CHECK(!strcmp(git_status_str(&st, st.branch_oid), "1111111111111111111111111111111111111111"));
    CHECK(!strcmp(git_status_str(&st, st.branch_head), "feature/x"));
    CHECK(!strcmp(git_status_str(&st, st.upstream), "origin/feature/x"));
    CHECK(st.has_ab && st.ahead == 2 && st.behind == 3);
    CHECK(!st.initial && !st.detached);
    CHECKF(st.entries.count == 10, "entries %u", st.entries.count);
    CHECK(st.conflicted == 2);

    const GitStatusEntry* e = find_entry(&st, "src/a b.c");
    CHECK(e && e->kind == GSK_ORDINARY && e->index_state == GFS_UNMODIFIED && e->worktree_state == GFS_MODIFIED);
    CHECK(e && e->mode_worktree == 0100644);
    e = find_entry(&st, "run.sh");
    CHECK(e && e->index_state == GFS_ADDED && e->mode_head == 0 && e->mode_index == 0100755);
    e = find_entry(&st, "new name.txt");
    CHECK(e && e->kind == GSK_RENAME && e->score == 87 && !strcmp(git_status_str(&st, e->orig_path), "old name.txt"));
    CHECK(e && e->index_state == GFS_RENAMED);
    e = find_entry(&st, "copy.txt");
    CHECK(e && e->kind == GSK_COPY && e->score == 100 && !strcmp(git_status_str(&st, e->orig_path), "orig.txt"));
    e = find_entry(&st, "conflict.txt");
    CHECK(e && e->kind == GSK_UNMERGED && e->conflict == GCK_BOTH_MODIFIED);
    CHECK(e && !strcmp(git_status_str(&st, e->oid_stage[2]), "3333333333333333333333333333333333333333"));
    e = find_entry(&st, "gone by us.txt");
    CHECK(e && e->conflict == GCK_DELETED_BY_US && e->mode_stage[1] == 0);
    e = find_entry(&st, "libs/sub");
    CHECK(e && e->submodule && e->sub_commit_changed && e->sub_modified && e->sub_untracked && e->mode_head == 0160000);
    e = find_entry(&st, "d\xc3\xbcr/\xe2\x9c\x93 file.txt");
    CHECK(e && e->kind == GSK_UNTRACKED && e->x == '?');
    e = find_entry(&st, "line\nbreak.txt");
    CHECK(e && e->kind == GSK_UNTRACKED);
    e = find_entry(&st, "build/out.o");
    CHECK(e && e->kind == GSK_IGNORED);
    git_status_free(&st);
}

TEST(test_status_parse_headers, "status: initial / detached / gone upstream headers") {
    static const char initial[] = "# branch.oid (initial)\0# branch.head main\0";
    GitStatus st;
    Err err;
    CHECK(git_status_parse(LIT(initial), &st, &err));
    CHECK(st.initial && st.branch_oid == 0 && !strcmp(git_status_str(&st, st.branch_head), "main") && !st.entries.count);
    git_status_free(&st);

    // Upstream configured but gone: no branch.ab line.
    static const char detached[] = "# branch.oid 1234567890123456789012345678901234567890\0# branch.head (detached)\0"
                                   "# branch.upstream origin/x\0";
    CHECK(git_status_parse(LIT(detached), &st, &err));
    CHECK(st.detached && st.branch_head == 0 && !st.has_ab && st.upstream);
    git_status_free(&st);

    CHECK(git_status_parse("", 0, &st, &err));
    CHECK(st.entries.count == 0);
    git_status_free(&st);
}

TEST(test_status_parse_malformed, "status: malformed / truncated input never crashes") {
    static const char bad[] =
        "1 .M N... 100644 100644 100644 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa good.txt\0"
        "1 .M N... 100644\0"                                    // too few fields
        "Z what is this\0"                                      // unknown record
        "1 .M N... 1006x4 100644 100644 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa badmode\0"
        "u UU N... 100644 100644 100644 100644 11 22 33 short-oids\0"
        "? \0"                                                  // empty path
        "?\0"
        "2 R. N... 100644 100644 100644 cccccccccccccccccccccccccccccccccccccccc cccccccccccccccccccccccccccccccccccccccc R200 x\0y\0"
        "# branch.ab +x -y\0"
        "2 R. N... 100644 100644 100644 cccccccccccccccccccccccccccccccccccccccc cccccccccccccccccccccccccccccccccccccccc R50 last.txt";   // orig missing
    GitStatus st;
    Err err = {};
    CHECK(!git_status_parse(LIT(bad), &st, &err));
    CHECKF(strstr(err.msg, "malformed") != nullptr, "%s", err.msg);
    CHECK(st.entries.count == 1 && find_entry(&st, "good.txt"));
    CHECK(!st.has_ab);
    git_status_free(&st);

    // Every truncation and some byte flips of the canned output: no crash, entries always have a path.
    const u32 n = (u32)(sizeof(CANNED) - 1);
    char buf[sizeof(CANNED)];
    for (u32 cut = 0; cut <= n; ++cut) {
        git_status_parse(CANNED, cut, &st, nullptr);
        for (u32 i = 0; i < st.entries.count; ++i) CHECK(st.entries.data[i].path != 0);
        git_status_free(&st);
    }
    u32 seed = 12345;
    for (u32 round = 0; round < 2000; ++round) {
        memcpy(buf, CANNED, n);
        for (u32 k = 0; k < 4; ++k) {
            seed = seed * 1664525u + 1013904223u;
            const u32 pos = (seed >> 8) % n;
            seed = seed * 1664525u + 1013904223u;
            static const char pool[] = { 0, ' ', '\n', 'R', 'u', '2', '1', '?', '#', '9', (char)0xff };
            buf[pos] = pool[(seed >> 8) % sizeof(pool)];
        }
        git_status_parse(buf, n, &st, nullptr);
        git_status_free(&st);
    }
}

TEST(test_status_conflict_kinds, "status: conflict kinds of XY") {
    struct C { char x, y; u8 k; };
    const C cases[] = { { 'D', 'D', GCK_BOTH_DELETED }, { 'A', 'U', GCK_ADDED_BY_US }, { 'U', 'D', GCK_DELETED_BY_THEM },
                        { 'U', 'A', GCK_ADDED_BY_THEM }, { 'D', 'U', GCK_DELETED_BY_US }, { 'A', 'A', GCK_BOTH_ADDED },
                        { 'U', 'U', GCK_BOTH_MODIFIED }, { 'M', 'M', GCK_NONE }, { '.', 'M', GCK_NONE } };
    for (const C& c : cases) CHECKF(git_conflict_kind(c.x, c.y) == c.k, "%c%c", c.x, c.y);
    CHECK(!strcmp(git_conflict_kind_name(GCK_DELETED_BY_THEM), "deleted by them"));
    CHECK(git_file_state('X') == GFS_UNKNOWN);
}

TEST(test_status_marker_count, "status: conflict marker counting") {
    static const char two[] = "a\n<<<<<<< HEAD\nx\n=======\ny\n>>>>>>> b\nmid\n<<<<<<< HEAD\nq\n=======\n>>>>>>> b\n";
    CHECK(git_count_conflict_markers(LIT(two)) == 2);
    static const char crlf[] = "<<<<<<< ours\r\nx\r\n=======\r\n>>>>>>> theirs\r\n";
    CHECK(git_count_conflict_markers(LIT(crlf)) == 1);
    static const char not_markers[] = "<<<<<<<< eight\n x <<<<<<< mid\n<<<<<<x\n<<<<<<";
    CHECK(git_count_conflict_markers(LIT(not_markers)) == 0);
    static const char bare_eol[] = "<<<<<<<\nfoo\n<<<<<<<";      // bare marker, also at EOF
    CHECK(git_count_conflict_markers(LIT(bare_eol)) == 2);
    static const char binary[] = "\0\0\n<<<<<<< x\n\0<<<<<<< y\n";     // second marker is not at a line start
    CHECK(git_count_conflict_markers(LIT(binary)) == 1);
    CHECK(git_count_conflict_markers("", 0) == 0);
}

TEST(test_status_repo, "status: modified / staged / renamed / untracked / deleted on a temp repo") {
    char dir[1024];
    test_repo("status_repo", true, dir, sizeof(dir));
    test_write(dir, "keep.txt", "one\ntwo\nthree\nfour\nfive\n");
    test_write(dir, "del.txt", "delete me\n");
    test_write(dir, "old name.txt", "rename me please, this is long enough to be similar\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "files", nullptr);

    test_write(dir, "README.md", "# changed\n");                 // worktree modified
    test_write(dir, "keep.txt", "one\ntwo\nthree\nfour\nFIVE\n");
    test_git(dir, "add", "keep.txt", nullptr);                   // staged
    test_git(dir, "mv", "old name.txt", "new name.txt", nullptr);
    test_git(dir, "rm", "-q", "del.txt", nullptr);
    test_write(dir, "d\xc3\xbcr/\xe2\x9c\x93 sp ace.txt", "untracked\n");

    GitStatus st;
    Err err;
    CHECKF(git_status(dir, nullptr, &st, &err), "%s", err.msg);
    CHECK(!strcmp(git_status_str(&st, st.branch_head), "main") && !st.initial);
    CHECK(!st.upstream && !st.has_ab);
    const GitStatusEntry* e = find_entry(&st, "README.md");
    CHECK(e && e->x == '.' && e->y == 'M');
    e = find_entry(&st, "keep.txt");
    CHECK(e && e->x == 'M' && e->y == '.');
    e = find_entry(&st, "new name.txt");
    CHECK(e && e->kind == GSK_RENAME && !strcmp(git_status_str(&st, e->orig_path), "old name.txt") && e->score == 100);
    e = find_entry(&st, "del.txt");
    CHECK(e && e->index_state == GFS_DELETED);
    e = find_entry(&st, "d\xc3\xbcr/\xe2\x9c\x93 sp ace.txt");
    CHECK(e && e->kind == GSK_UNTRACKED);
    CHECKF(st.entries.count == 5, "entries %u", st.entries.count);
    git_status_free(&st);

    GitStatusOpts o;
    o.no_untracked = true;
    CHECK(git_status(dir, &o, &st, &err));
    CHECK(st.entries.count == 4);
    git_status_free(&st);

    CHECK(!git_status("Z:\\definitely\\not\\here", nullptr, &st, &err));
    CHECK(err.msg[0] != 0);
    git_status_free(&st);
}

TEST(test_status_unborn_detached, "status: unborn and detached HEAD") {
    char dir[1024];
    test_repo("status_unborn", false, dir, sizeof(dir));
    test_write(dir, "a.txt", "a\n");
    GitStatus st;
    Err err;
    CHECKF(git_status(dir, nullptr, &st, &err), "%s", err.msg);
    CHECK(st.initial && !strcmp(git_status_str(&st, st.branch_head), "main"));
    CHECK(st.entries.count == 1 && st.entries.data[0].kind == GSK_UNTRACKED);
    git_status_free(&st);

    test_repo("status_detached", true, dir, sizeof(dir));
    test_git(dir, "checkout", "-q", "--detach", nullptr);
    CHECK(git_status(dir, nullptr, &st, &err));
    CHECK(st.detached && st.branch_oid && !st.branch_head);
    git_status_free(&st);
}

TEST(test_status_conflicts, "status: real merge conflicts (both modified, deleted by them, both added) + markers") {
    char dir[1024];
    test_repo("status_conflict", true, dir, sizeof(dir));
    test_write(dir, "both.txt", "line 1\nline 2\nline 3\n");
    test_write(dir, "moddel.txt", "base\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "base", nullptr);
    test_git(dir, "checkout", "-q", "-b", "feature", nullptr);
    test_write(dir, "both.txt", "line 1\nFEATURE\nline 3\n");
    test_git(dir, "rm", "-q", "moddel.txt", nullptr);
    test_write(dir, "added.txt", "feature version\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "feature", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);
    test_write(dir, "both.txt", "line 1\nMAIN\nline 3\n");
    test_write(dir, "moddel.txt", "modified on main\n");
    test_write(dir, "added.txt", "main version\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "main", nullptr);
    const char* merge[] = { "merge", "feature" };
    ProcResult r;
    CHECK(!git_simple(dir, merge, 2, &r));       // conflicts: exit 1
    proc_result_free(&r);

    GitStatus st;
    Err err;
    CHECKF(git_status(dir, nullptr, &st, &err), "%s", err.msg);
    CHECKF(st.conflicted == 3, "conflicted %u", st.conflicted);
    const GitStatusEntry* e = find_entry(&st, "both.txt");
    CHECK(e && e->conflict == GCK_BOTH_MODIFIED);
    e = find_entry(&st, "moddel.txt");
    CHECK(e && e->conflict == GCK_DELETED_BY_THEM);
    e = find_entry(&st, "added.txt");
    CHECK(e && e->conflict == GCK_BOTH_ADDED);
    git_status_free(&st);

    u32 markers = 99;
    CHECKF(git_conflict_markers(dir, "both.txt", 0, &markers, &err), "%s", err.msg);
    CHECK(markers == 1);
    CHECK(git_conflict_markers(dir, "moddel.txt", 0, &markers, &err) && markers == 0);
    CHECK(!git_conflict_markers(dir, "../outside.txt", 0, &markers, &err));
    CHECK(!git_conflict_markers(dir, "C:/Windows/win.ini", 0, &markers, &err));
    CHECK(!git_conflict_markers(dir, "missing.txt", 0, &markers, &err));
    // Bounded read: only the first bytes are scanned.
    CHECK(git_conflict_markers(dir, "both.txt", 3, &markers, &err) && markers == 0);
}

TEST(test_status_upstream, "status: upstream ahead / behind") {
    char origin[1024], dir[1024], other[1024];
    test_bare_repo("status_origin", origin, sizeof(origin));
    test_repo("status_up", true, dir, sizeof(dir));
    test_git(dir, "remote", "add", "origin", origin, nullptr);
    test_git(dir, "push", "-q", "-u", "origin", "main", nullptr);
    test_dir("status_other", other, sizeof(other));
    test_git(other, "clone", "-q", origin, ".", nullptr);
    test_write(other, "x.txt", "x\n");
    test_git(other, "add", "x.txt", nullptr);
    test_git(other, "commit", "-q", "-m", "other", nullptr);
    test_git(other, "push", "-q", "origin", "main", nullptr);
    test_write(dir, "y.txt", "y\n");
    test_git(dir, "add", "y.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "mine 1", nullptr);
    test_write(dir, "y.txt", "yy\n");
    test_git(dir, "commit", "-q", "-am", "mine 2", nullptr);
    test_git(dir, "fetch", "-q", nullptr);

    GitStatus st;
    Err err;
    CHECKF(git_status(dir, nullptr, &st, &err), "%s", err.msg);
    CHECK(!strcmp(git_status_str(&st, st.upstream), "origin/main"));
    CHECKF(st.has_ab && st.ahead == 2 && st.behind == 1, "ab %u %u", st.ahead, st.behind);
    git_status_free(&st);
}
