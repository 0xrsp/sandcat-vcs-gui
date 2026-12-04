#include "test.h"
#include "git/commit.h"
#include "git/diff.h"
#include "git/git.h"
#include <windows.h>
#include <string.h>

static bool out_eq(const char* dir, const char* want, const char* a0, const char* a1 = nullptr, const char* a2 = nullptr,
                   const char* a3 = nullptr) {
    Vec<char> out = {};
    test_git_out(dir, &out, a0, a1, a2, a3, nullptr);
    const bool ok = out.data && !strcmp(out.data, want);
    if (!ok) CHECKF(false, "git %s %s: got [%s], want [%s]", a0, a1 ? a1 : "", out.data ? out.data : "", want);
    vec_free(&out);
    return ok;
}

static bool msg_is(const char* message, const char* const* co, u32 n, const char* want) {
    Vec<char> v = {};
    git_commit_message_build(message, co, n, &v);
    const bool ok = v.data && !strcmp(v.data, want);
    if (!ok) CHECKF(false, "message:\n[%s]\nwant:\n[%s]", v.data ? v.data : "", want);
    vec_free(&v);
    return ok;
}

TEST(test_commit_message_build, "commit: message + co-author trailers") {
    const char* a[] = { "A <a@x>" };
    const char* ab[] = { "A <a@x>", "B <b@x>" };
    msg_is("Summary", nullptr, 0, "Summary\n");
    msg_is("Summary\n\nBody\n\n", a, 1, "Summary\n\nBody\n\nCo-authored-by: A <a@x>\n");
    msg_is("Summary\n\nBody\n\nSigned-off-by: Me <m@x>", ab, 2,
           "Summary\n\nBody\n\nSigned-off-by: Me <m@x>\nCo-authored-by: A <a@x>\nCo-authored-by: B <b@x>\n");
    msg_is("Summary: with colon", a, 1, "Summary: with colon\n\nCo-authored-by: A <a@x>\n");
    msg_is("S\n\nCo-authored-by: A <a@x>", ab, 2, "S\n\nCo-authored-by: A <a@x>\nCo-authored-by: B <b@x>\n");
    msg_is("S\n\nCo-authored-by: A <a@x>", a, 1, "S\n\nCo-authored-by: A <a@x>\n");
    msg_is("S\n\nBody line: not only trailers\nmore", a, 1, "S\n\nBody line: not only trailers\nmore\n\nCo-authored-by: A <a@x>\n");
}

TEST(test_commit_create_amend, "commit: create (stdin message, cleanup, co-authors), amend") {
    char dir[1024];
    test_repo("commit_create", true, dir, sizeof(dir));
    test_write(dir, "a.txt", "a\n");
    test_git(dir, "add", "a.txt", nullptr);
    const char* co[] = { "Pair Person <pair@example.com>" };
    GitCommitOpts o = {};
    o.message = "Subject \xc3\xa4\n\n# a comment line\nBody\n\n\n";
    o.coauthors = co;
    o.coauthor_count = 1;
    GitCommitResult res;
    Err err = {};
    CHECKF(git_commit_create(dir, &o, &res, &err), "%s", err.msg);
    Vec<char> head = {}, parent = {};
    test_git_out(dir, &head, "rev-parse", "HEAD", nullptr);
    CHECK(head.data && !strcmp(head.data, res.sha));
    // --cleanup=whitespace: '#' lines are message text ("#123 fixes ..."), trailing blank lines go.
    out_eq(dir, "Subject \xc3\xa4\n\n# a comment line\nBody\n\nCo-authored-by: Pair Person <pair@example.com>", "log", "-1", "--format=%B");
    out_eq(dir, "Pair Person <pair@example.com>", "log", "-1", "--format=%(trailers:key=Co-authored-by,valueonly)");
    test_git_out(dir, &parent, "rev-parse", "HEAD~1", nullptr);

    // Amend: same parent, new message, new sha.
    o = {};
    o.message = "Amended";
    o.amend = true;
    GitCommitResult res2;
    CHECKF(git_commit_create(dir, &o, &res2, &err), "%s", err.msg);
    CHECK(strcmp(res.sha, res2.sha) != 0);
    out_eq(dir, "Amended", "log", "-1", "--format=%B");
    out_eq(dir, parent.data ? parent.data : "", "rev-parse", "HEAD~1");
    out_eq(dir, "2", "rev-list", "--count", "HEAD");

    // Nothing staged: git's own message; empty message after cleanup: refused.
    o = {};
    o.message = "nothing";
    CHECK(!git_commit_create(dir, &o, &res, &err) && err.msg[0]);
    o.allow_empty = true;
    CHECK(git_commit_create(dir, &o, &res, &err));
    o.message = " \n\n \n";
    CHECK(!git_commit_create(dir, &o, &res, &err));
    o.message = "#123 fixes the crash";
    CHECKF(git_commit_create(dir, &o, &res, &err), "%s", err.msg);
    out_eq(dir, "#123 fixes the crash", "log", "-1", "--format=%B");
    vec_free(&head);
    vec_free(&parent);
}

TEST(test_commit_undo, "commit: undo (normal, root, detached root, none)") {
    char dir[1024];
    test_repo("commit_undo", true, dir, sizeof(dir));
    Vec<char> first = {};
    test_git_out(dir, &first, "rev-parse", "HEAD", nullptr);
    test_write(dir, "a.txt", "a\n");
    test_git(dir, "add", "a.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "Second\n\nwith body", nullptr);

    GitCommitUndo u;
    Err err = {};
    CHECKF(git_commit_undo(dir, &u, &err), "%s", err.msg);
    CHECK(!u.was_root && u.message.data && !strcmp(u.message.data, "Second\n\nwith body"));
    out_eq(dir, first.data ? first.data : "", "rev-parse", "HEAD");
    out_eq(dir, "A\ta.txt", "diff", "--cached", "--name-status");
    git_commit_undo_free(&u);

    // Root commit: the branch becomes unborn, the index keeps the files.
    test_git(dir, "reset", "-q", nullptr);
    CHECKF(git_commit_undo(dir, &u, &err), "%s", err.msg);
    CHECK(u.was_root && u.message.data && !strcmp(u.message.data, "Initial commit"));
    CHECK(!strcmp(u.sha, first.data ? first.data : ""));
    CHECK(diff_head_unborn(dir));
    out_eq(dir, "refs/heads/main", "symbolic-ref", "HEAD");
    out_eq(dir, "README.md", "ls-files");
    git_commit_undo_free(&u);
    CHECK(!git_commit_undo(dir, &u, &err));        // nothing left
    git_commit_undo_free(&u);

    // Commit again after undoing the root works.
    GitCommitOpts o = {};
    o.message = "Again";
    GitCommitResult res;
    CHECKF(git_commit_create(dir, &o, &res, &err), "%s", err.msg);

    // Detached HEAD at a root commit: refused, nothing changes.
    test_git(dir, "switch", "-q", "--detach", "HEAD", nullptr);
    CHECK(!git_commit_undo(dir, &u, &err) && err.msg[0]);
    git_commit_undo_free(&u);
    out_eq(dir, res.sha, "rev-parse", "HEAD");
    vec_free(&first);
}

TEST(test_commit_identity, "commit: identity check / missing identity error") {
    char dir[1024];
    test_repo("commit_ident", true, dir, sizeof(dir));
    GitIdentity id;
    Err err = {};
    CHECK(git_identity_check(dir, &id, &err));
    CHECK(!strcmp(id.name, "Test Author") && !strcmp(id.email, "author@example.com"));

    static const wchar_t* vars[] = { L"GIT_AUTHOR_NAME", L"GIT_AUTHOR_EMAIL", L"GIT_COMMITTER_NAME", L"GIT_COMMITTER_EMAIL", L"EMAIL" };
    wchar_t saved[ARRAY_COUNT(vars)][256];
    bool had[ARRAY_COUNT(vars)];
    for (u32 i = 0; i < ARRAY_COUNT(vars); ++i) {
        had[i] = GetEnvironmentVariableW(vars[i], saved[i], 256) > 0;
        SetEnvironmentVariableW(vars[i], nullptr);
    }
    CHECK(!git_identity_check(dir, &id, &err) && git_identity_missing(&err));
    test_write(dir, "a.txt", "a\n");
    test_git(dir, "add", "a.txt", nullptr);
    GitCommitOpts o = {};
    o.message = "no identity";
    GitCommitResult res;
    CHECK(!git_commit_create(dir, &o, &res, &err) && git_identity_missing(&err));
    test_git(dir, "config", "user.name", "Local User", nullptr);
    test_git(dir, "config", "user.email", "local@example.com", nullptr);
    CHECK(git_identity_check(dir, &id, &err) && !strcmp(id.name, "Local User") && !strcmp(id.email, "local@example.com"));
    CHECKF(git_commit_create(dir, &o, &res, &err), "%s", err.msg);
    out_eq(dir, "Local User <local@example.com>", "log", "-1", "--format=%an <%ae>");
    for (u32 i = 0; i < ARRAY_COUNT(vars); ++i) SetEnvironmentVariableW(vars[i], had[i] ? saved[i] : nullptr);

    Err other = {};
    err_set(&other, "fatal: something else");
    CHECK(!git_identity_missing(&other));
    err_set(&other, "*** Please tell me who you are.");
    CHECK(git_identity_missing(&other));
}
