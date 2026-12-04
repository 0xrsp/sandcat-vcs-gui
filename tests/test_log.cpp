#include "test.h"
#include "git/log.h"
#include <stdio.h>
#include <string.h>

#define LIT(s) s, (u32)(sizeof(s) - 1)
#define RS "\x1e"   // always its own literal: "\x1e" "abc" (a hex escape would swallow following hex digits)

static const char SHA1[] = "1111111111111111111111111111111111111111";
static const char SHA2[] = "2222222222222222222222222222222222222222";

static const char CANNED[] =
    "1111111111111111111111111111111111111111" RS "2222222222222222222222222222222222222222 3333333333333333333333333333333333333333" RS
    "1767225600 +0100" RS "1767229200 -0830" RS "HEAD -> refs/heads/main, tag: refs/tags/v1.0, refs/remotes/origin/main" RS
    "J\xc3\xb6hn Doe" RS "john@example.com" RS "Comm Itter" RS "c@example.com" RS "Merge stuff" RS
    "Body line 1\nwith " RS " a separator inside\n\n\0"
    "2222222222222222222222222222222222222222" RS "" RS "1700000000 +0000" RS "1700000000 +0000" RS "" RS
    "A" RS "a@x" RS "C" RS "c@x" RS "root" RS "\0";

static const GitCommit* find_commit(const GitLog* l, const char* sha) {
    for (u32 i = 0; i < l->commits.count; ++i)
        if (!strcmp(git_log_str(l, l->commits.data[i].sha), sha)) return &l->commits.data[i];
    return nullptr;
}

static const GitCommit* find_subject(const GitLog* l, const char* subject) {
    for (u32 i = 0; i < l->commits.count; ++i)
        if (!strcmp(git_log_str(l, l->commits.data[i].subject), subject)) return &l->commits.data[i];
    return nullptr;
}

TEST(test_log_parse_canned, "log: parse canned records") {
    GitLog l = {};
    Err err;
    CHECKF(git_log_parse(LIT(CANNED), false, &l, &err), "%s", err.msg);
    CHECK(l.commits.count == 2);
    const GitCommit* c = find_commit(&l, SHA1);
    CHECK(c != nullptr);
    if (c) {
        CHECK(c->parent_count == 2 && !strcmp(git_commit_parent(&l, c, 0), SHA2));
        CHECK(!strcmp(git_commit_parent(&l, c, 5), ""));
        CHECK(c->author_time == 1767225600 && c->author_tz == 60);
        CHECK(c->committer_time == 1767229200 && c->committer_tz == -(8 * 60 + 30));
        CHECK(!strcmp(git_log_str(&l, c->author_name), "J\xc3\xb6hn Doe"));
        CHECK(!strcmp(git_log_str(&l, c->committer_email), "c@example.com"));
        CHECK(!strcmp(git_log_str(&l, c->subject), "Merge stuff"));
        CHECKF(!strcmp(git_log_str(&l, c->body), "Body line 1\nwith " RS " a separator inside"), "[%s]", git_log_str(&l, c->body));
        CHECK(c->ref_count == 4);
        if (c->ref_count == 4) {
            const GitCommitRef* r = &l.refs.data[c->ref_first];
            CHECK(r[0].kind == GIT_REF_HEAD && !strcmp(git_log_str(&l, r[0].name), "HEAD"));
            CHECK(r[1].kind == GIT_REF_LOCAL && r[1].head && !strcmp(git_log_str(&l, r[1].name), "main"));
            CHECK(!strcmp(git_log_str(&l, r[1].full), "refs/heads/main"));
            CHECK(r[2].kind == GIT_REF_TAG && !strcmp(git_log_str(&l, r[2].name), "v1.0"));
            CHECK(r[3].kind == GIT_REF_REMOTE && !strcmp(git_log_str(&l, r[3].name), "origin/main"));
        }
    }
    c = find_commit(&l, SHA2);
    CHECK(c && c->parent_count == 0 && c->ref_count == 0 && c->body == 0);
    git_log_free(&l);
}

TEST(test_log_parse_refs, "log: %D decorations") {
    GitLog l = {};
    git_text_add(&l.text, "", 0);
    static const char d[] = "HEAD, tag: refs/tags/a, refs/stash, grafted, refs/remotes/up/feat/x, refs/heads/origin/x";
    CHECK(git_log_parse_refs(LIT(d), &l) == 6);
    CHECK(l.refs.data[0].kind == GIT_REF_HEAD && !l.refs.data[0].head);
    CHECK(l.refs.data[1].kind == GIT_REF_TAG && !strcmp(git_log_str(&l, l.refs.data[1].name), "a"));
    CHECK(l.refs.data[2].kind == GIT_REF_OTHER && !strcmp(git_log_str(&l, l.refs.data[2].name), "refs/stash"));
    CHECK(l.refs.data[3].kind == GIT_REF_OTHER && !strcmp(git_log_str(&l, l.refs.data[3].name), "grafted"));
    CHECK(l.refs.data[4].kind == GIT_REF_REMOTE && !strcmp(git_log_str(&l, l.refs.data[4].name), "up/feat/x"));
    // a local branch called "origin/x" stays local thanks to full refnames
    CHECK(l.refs.data[5].kind == GIT_REF_LOCAL && !strcmp(git_log_str(&l, l.refs.data[5].name), "origin/x"));
    CHECK(git_log_parse_refs("", 0, &l) == 0);
    CHECK(git_log_parse_refs(LIT("refs/heads/, , "), &l) == 0);
    CHECK(git_log_parse_refs(LIT("HEAD -> "), &l) == 1);      // the HEAD part only
    git_log_free(&l);
}

TEST(test_log_parse_malformed, "log: malformed / truncated records") {
    static const char bad[] =
        "zzzz" RS "" RS "1" RS "1" RS "" RS "a" RS "b" RS "c" RS "d" RS "s" RS "\0"                    // bad sha
        "1111111111111111111111111111111111111111" RS "" RS "1700000000 +0000\0"                       // too few fields
        "1111111111111111111111111111111111111111" RS "" RS "x" RS "1" RS "" RS "a" RS "b" RS "c" RS "d" RS "s" RS "\0"  // bad date
        "2222222222222222222222222222222222222222" RS "" RS "1 +0000" RS "2 +01" RS "" RS "a" RS "b" RS "c" RS "d" RS "ok" RS "";
    GitLog l = {};
    Err err = {};
    CHECK(!git_log_parse(LIT(bad), false, &l, &err));
    CHECKF(strstr(err.msg, "3 malformed") != nullptr, "%s", err.msg);
    CHECK(l.commits.count == 1 && find_subject(&l, "ok") && l.commits.data[0].committer_tz == 0);
    git_log_free(&l);

    const u32 n = (u32)(sizeof(CANNED) - 1);
    for (u32 cut = 0; cut <= n; ++cut) {
        GitLog t = {};
        git_log_parse(CANNED, cut, cut & 1, &t, nullptr);
        for (u32 i = 0; i < t.commits.count; ++i) {
            const GitCommit& c = t.commits.data[i];
            CHECK(c.parent_first + c.parent_count <= t.parents.count && c.ref_first + c.ref_count <= t.refs.count);
        }
        git_log_free(&t);
    }
}

// main: Initial commit, then 4 commits (2 touch src/a.txt), tag v1 at the 3rd, feature branch with one commit.
static void history_repo(const char* name, char* dir, u32 cap) {
    test_repo(name, true, dir, cap);
    test_write(dir, "src/a.txt", "a1\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "Add a", nullptr);
    test_write(dir, "b.txt", "b\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "Fix the BUG in b", "-m", "Body para 1", "-m", "Body para 2", nullptr);
    test_git(dir, "tag", "v1", nullptr);
    test_write(dir, "src/a.txt", "a2\n");
    test_git(dir, "commit", "-q", "-am", "Change a", "--author", "Zo\xc3\xab Writer <zoe@example.com>", nullptr);
    test_write(dir, "c.txt", "c\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "Add c", nullptr);
    test_git(dir, "branch", "feature", "HEAD~1", nullptr);
}

TEST(test_log_repo, "log: paging, rev, path filter, decorations, full message") {
    char dir[1024];
    history_repo("log_repo", dir, sizeof(dir));
    GitLog l;
    Err err;
    CHECKF(git_log(dir, nullptr, &l, &err), "%s", err.msg);
    CHECKF(l.commits.count == 5, "count %u", l.commits.count);
    if (l.commits.count == 5) {
        CHECK(!strcmp(git_log_str(&l, l.commits.data[0].subject), "Add c"));
        CHECK(!strcmp(git_log_str(&l, l.commits.data[4].subject), "Initial commit") && l.commits.data[4].parent_count == 0);
        CHECK(l.commits.data[0].parent_count == 1 && !strcmp(git_commit_parent(&l, &l.commits.data[0], 0), git_log_str(&l, l.commits.data[1].sha)));
        CHECK(l.commits.data[0].author_time == 1767225600 && l.commits.data[0].author_tz == 0);
        CHECK(!strcmp(git_log_str(&l, l.commits.data[0].author_name), "Test Author"));
        CHECK(!strcmp(git_log_str(&l, l.commits.data[0].committer_name), "Test Committer"));
    }
    const GitCommit* c = find_subject(&l, "Fix the BUG in b");
    CHECK(c && !strcmp(git_log_str(&l, c->body), "Body para 1\n\nBody para 2") && c->message == 0);
    bool tag = false, head = false, feature = false;
    for (u32 i = 0; i < l.refs.count; ++i) {
        const GitCommitRef& r = l.refs.data[i];
        if (r.kind == GIT_REF_TAG && !strcmp(git_log_str(&l, r.name), "v1")) tag = true;
        if (r.kind == GIT_REF_LOCAL && r.head && !strcmp(git_log_str(&l, r.name), "main")) head = true;
        if (r.kind == GIT_REF_LOCAL && !r.head && !strcmp(git_log_str(&l, r.name), "feature")) feature = true;
    }
    CHECK(tag && head && feature);
    git_log_free(&l);

    GitLogOpts o;
    o.skip = 1;
    o.max_count = 2;
    CHECK(git_log(dir, &o, &l, &err) && l.commits.count == 2);
    CHECK(l.commits.count == 2 && !strcmp(git_log_str(&l, l.commits.data[0].subject), "Change a"));
    git_log_free(&l);

    o = {};
    o.path = "src/a.txt";
    CHECK(git_log(dir, &o, &l, &err) && l.commits.count == 2);
    git_log_free(&l);

    o = {};
    o.rev = "v1..main";
    CHECK(git_log(dir, &o, &l, &err) && l.commits.count == 2);
    git_log_free(&l);

    o = {};
    o.rev = "feature";
    o.full_message = true;
    o.max_count = 10;
    CHECK(git_log(dir, &o, &l, &err) && l.commits.count == 4);
    c = find_subject(&l, "Fix the BUG in b");
    CHECK(c && !strcmp(git_log_str(&l, c->message), "Fix the BUG in b\n\nBody para 1\n\nBody para 2"));
    CHECK(c && !strcmp(git_log_str(&l, c->body), "Body para 1\n\nBody para 2"));
    git_log_free(&l);

    o = {};
    o.rev = "--output=x";
    CHECK(!git_log(dir, &o, &l, &err));
    git_log_free(&l);
    o.rev = "no-such-branch";
    CHECK(!git_log(dir, &o, &l, &err) && err.msg[0]);
    git_log_free(&l);

    o = {};
    o.grep = "bug";
    o.ignore_case = true;
    CHECK(git_log(dir, &o, &l, &err) && l.commits.count == 1);
    git_log_free(&l);
}

TEST(test_log_unborn, "log: unborn HEAD gives an empty list") {
    char dir[1024];
    test_repo("log_unborn", false, dir, sizeof(dir));
    GitLog l;
    Err err;
    CHECKF(git_log(dir, nullptr, &l, &err), "%s", err.msg);
    CHECK(l.commits.count == 0);
    git_log_free(&l);
    GitLogOpts o;
    o.all = true;
    CHECK(git_log(dir, &o, &l, &err) && l.commits.count == 0);
    git_log_free(&l);
    CHECK(git_log_search(dir, nullptr, "x", 0, &l, &err) && l.commits.count == 0);
    git_log_free(&l);
}

TEST(test_log_search, "log: search by message / author / sha prefix") {
    char dir[1024];
    history_repo("log_search", dir, sizeof(dir));
    GitLog l;
    Err err;
    CHECKF(git_log_search(dir, nullptr, "bug", 0, &l, &err), "%s", err.msg);
    CHECK(l.commits.count == 1 && find_subject(&l, "Fix the BUG in b"));
    git_log_free(&l);

    CHECK(git_log_search(dir, nullptr, "zoe@EXAMPLE", 0, &l, &err));
    CHECK(l.commits.count == 1 && find_subject(&l, "Change a"));
    git_log_free(&l);

    // "Add" matches two subjects; "a" matches messages and every author ("Test Author") -> unique list of all 5
    CHECK(git_log_search(dir, nullptr, "add", 0, &l, &err) && l.commits.count == 2);
    git_log_free(&l);
    CHECK(git_log_search(dir, nullptr, "a", 0, &l, &err) && l.commits.count == 5);
    git_log_free(&l);
    CHECK(git_log_search(dir, nullptr, "a", 3, &l, &err) && l.commits.count == 3);
    git_log_free(&l);

    Vec<char> sha = {};
    test_git_out(dir, &sha, "rev-parse", "HEAD~2", nullptr);
    char prefix[16];
    snprintf(prefix, sizeof(prefix), "%.8s", sha.data);
    CHECK(git_log_search(dir, nullptr, prefix, 0, &l, &err) && l.commits.count >= 1 && find_commit(&l, sha.data));
    git_log_free(&l);
    vec_free(&sha);

    CHECK(git_log_search(dir, nullptr, "no match at all", 0, &l, &err) && l.commits.count == 0);
    git_log_free(&l);
    CHECK(git_log_search(dir, "feature", "Add c", 0, &l, &err) && l.commits.count == 0);
    git_log_free(&l);
    CHECK(git_log_search(dir, nullptr, "", 2, &l, &err) && l.commits.count == 2);
    git_log_free(&l);
}

TEST(test_log_unpushed, "log: unpushed commits with and without upstream") {
    char origin[1024], dir[1024];
    GitStrList u;
    bool has_up = true;
    Err err;
    test_repo("log_unpushed_unborn", false, dir, sizeof(dir));
    CHECKF(git_unpushed(dir, 0, &u, &has_up, &err), "%s", err.msg);
    CHECK(u.items.count == 0 && !has_up);
    git_str_list_free(&u);

    test_repo("log_unpushed", true, dir, sizeof(dir));
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "two", nullptr);
    CHECK(git_unpushed(dir, 0, &u, &has_up, &err) && u.items.count == 2 && !has_up);
    git_str_list_free(&u);

    test_bare_repo("log_unpushed_origin", origin, sizeof(origin));
    test_git(dir, "remote", "add", "origin", origin, nullptr);
    test_git(dir, "push", "-q", "-u", "origin", "main", nullptr);
    CHECK(git_unpushed(dir, 0, &u, &has_up, &err) && u.items.count == 0 && has_up);
    git_str_list_free(&u);
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "three", nullptr);
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "four", nullptr);
    Vec<char> head = {};
    test_git_out(dir, &head, "rev-parse", "HEAD", nullptr);
    CHECK(git_unpushed(dir, 0, &u, &has_up, &err) && u.items.count == 2 && has_up);
    CHECK(git_str_list_contains(&u, head.data));
    git_str_list_free(&u);
    CHECK(git_unpushed(dir, 1, &u, &has_up, &err) && u.items.count == 1);
    git_str_list_free(&u);

    // A new local branch without upstream: commits not on any remote.
    test_git(dir, "checkout", "-q", "-b", "topic", nullptr);
    test_git(dir, "commit", "-q", "--allow-empty", "-m", "five", nullptr);
    CHECK(git_unpushed(dir, 0, &u, &has_up, &err) && u.items.count == 3 && !has_up);
    git_str_list_free(&u);
    vec_free(&head);
}

static const GitCommitFile* find_file(const GitCommitDetail* d, const char* path) {
    for (u32 i = 0; i < d->files.count; ++i)
        if (!strcmp(git_detail_str(d, d->files.data[i].path), path)) return &d->files.data[i];
    return nullptr;
}

TEST(test_log_detail, "log: commit detail (root, modify, rename, binary, delete, merge)") {
    char dir[1024];
    test_repo("log_detail", true, dir, sizeof(dir));
    GitCommitDetail d;
    Err err;
    CHECKF(git_commit_detail(dir, "HEAD", &d, &err), "%s", err.msg);
    CHECK(d.files.count == 1 && find_file(&d, "README.md"));
    const GitCommitFile* f = find_file(&d, "README.md");
    CHECK(f && f->status == 'A' && f->added == 1 && f->removed == 0 && f->new_mode == 0100644);
    CHECK(d.log.commits.count == 1 && !strcmp(git_log_str(&d.log, d.log.commits.data[0].message), "Initial commit"));
    git_commit_detail_free(&d);

    test_write(dir, "long.txt", "l1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\nl10\n");
    test_write(dir, "gone.txt", "bye\n");
    test_write(dir, "mod.txt", "x\ny\n");
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "setup", nullptr);
    test_write(dir, "d\xc3\xafr/l\xc3\xb6ng file.txt", "l1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\nCHANGED\n");
    test_git(dir, "rm", "-q", "long.txt", "gone.txt", nullptr);
    test_write(dir, "mod.txt", "x\nY\nz\n");
    test_write_bytes(dir, "bin.dat", "\x00\x01\x02\x00\xff", 5);
    test_git(dir, "add", "-A", nullptr);
    test_git(dir, "commit", "-q", "-m", "Mixed", "-m", "details here", nullptr);

    CHECKF(git_commit_detail(dir, "HEAD", &d, &err), "%s", err.msg);
    CHECKF(d.files.count == 4, "files %u", d.files.count);
    f = find_file(&d, "d\xc3\xafr/l\xc3\xb6ng file.txt");
    CHECK(f && f->status == 'R' && f->score >= 50 && f->score < 100 && !strcmp(git_detail_str(&d, f->old_path), "long.txt"));
    CHECK(f && f->added == 1 && f->removed == 1);
    f = find_file(&d, "gone.txt");
    CHECK(f && f->status == 'D' && f->removed == 1 && f->new_mode == 0);
    f = find_file(&d, "mod.txt");
    CHECK(f && f->status == 'M' && f->added == 2 && f->removed == 1);
    f = find_file(&d, "bin.dat");
    CHECK(f && f->status == 'A' && f->binary);
    CHECK(!strcmp(git_log_str(&d.log, d.log.commits.data[0].message), "Mixed\n\ndetails here"));
    git_commit_detail_free(&d);

    // Merge commit: files vs the first parent = what the merged branch brought in.
    test_git(dir, "checkout", "-q", "-b", "side", nullptr);
    test_write(dir, "side.txt", "side\n");
    test_git(dir, "add", "side.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "side", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);
    test_write(dir, "main.txt", "main\n");
    test_git(dir, "add", "main.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "main", nullptr);
    test_git(dir, "merge", "-q", "--no-edit", "side", nullptr);
    CHECKF(git_commit_detail(dir, "HEAD", &d, &err), "%s", err.msg);
    CHECK(d.log.commits.count == 1 && d.log.commits.data[0].parent_count == 2);
    CHECK(d.files.count == 1 && find_file(&d, "side.txt"));
    git_commit_detail_free(&d);

    CHECK(!git_commit_detail(dir, "nope", &d, &err) && err.msg[0]);
    git_commit_detail_free(&d);
    CHECK(!git_commit_detail(dir, "", &d, &err));
    git_commit_detail_free(&d);
}

TEST(test_log_diff_tree_parse, "log: diff-tree raw + numstat parsing") {
    static const char out[] =
        ":100644 100644 aaaa bbbb M\0src/a b.txt\0"
        ":000000 100644 0000 cccc A\0bin.dat\0"
        ":100644 100755 dddd eeee R090\0old name\0new\nname\0"
        "1\t2\tsrc/a b.txt\0"
        "-\t-\tbin.dat\0"
        "3\t0\t\0old name\0new\nname\0";
    Vec<GitCommitFile> files = {};
    Vec<char> text = {};
    Err err;
    CHECKF(git_diff_tree_parse(LIT(out), &files, &text, &err), "%s", err.msg);
    CHECK(files.count == 3);
    if (files.count == 3) {
        CHECK(files.data[0].status == 'M' && files.data[0].added == 1 && files.data[0].removed == 2);
        CHECK(files.data[1].status == 'A' && files.data[1].binary && files.data[1].old_mode == 0);
        CHECK(files.data[2].status == 'R' && files.data[2].score == 90 && files.data[2].added == 3);
        CHECK(!strcmp(git_text_get(&text, files.data[2].path), "new\nname") && !strcmp(git_text_get(&text, files.data[2].old_path), "old name"));
        CHECK(files.data[2].new_mode == 0100755);
    }
    vec_free(&files);
    vec_free(&text);

    static const char bad[] = ":100644 garbage\0p\0x\ty\tp\0:100644 100644 a b M";
    CHECK(!git_diff_tree_parse(LIT(bad), &files, &text, &err));
    vec_free(&files);
    vec_free(&text);
    for (u32 cut = 0; cut <= sizeof(out) - 1; ++cut) {
        git_diff_tree_parse(out, cut, &files, &text, nullptr);
        for (u32 i = 0; i < files.count; ++i) CHECK(files.data[i].path < text.count);
        vec_free(&files);
        vec_free(&text);
    }
}
