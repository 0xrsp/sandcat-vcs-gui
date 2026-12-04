// End-to-end: the Changes tab driven through the real GUI (e2e.h): partial commit, amend + undo, discard lines,
// stash + restore.
#include "e2e.h"
#include <stdio.h>
#include <string.h>

// 20 lines "line 01".."line 20"; `changed` lines get " changed" appended.
static void write_lines(const char* repo, const char* rel, const u32* changed, u32 n) {
    char text[1024];
    u32 used = 0;
    for (u32 i = 1; i <= 20; ++i) {
        bool c = false;
        for (u32 k = 0; k < n; ++k) c |= changed[k] == i;
        used += (u32)snprintf(text + used, sizeof(text) - used, "line %02u%s\n", i, c ? " changed" : "");
    }
    test_write(repo, rel, text);
}

// A repo with a.txt committed, then lines 2 and 18 changed (two hunks) and an untracked b.txt.
static const char* two_hunk_repo(const char* name, char* buf, u32 cap) {
    e2e_repo(name, false, buf, cap);
    write_lines(buf, "a.txt", nullptr, 0);
    test_git(buf, "add", "a.txt", nullptr);
    test_git(buf, "commit", "-q", "-m", "Initial commit", nullptr);
    const u32 changed[] = { 2, 18 };
    write_lines(buf, "a.txt", changed, 2);
    test_write(buf, "b.txt", "new file\n");
    return buf;
}

TEST(test_e2e_partial_commit, "e2e: partial (line-level) commit") {
    if (!e2e_gui_available("e2e partial commit")) return;
    char repo[1024];
    two_hunk_repo("e2e-partial", repo, sizeof(repo));
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "act:changes.select:a.txt\n"
            "act:changes.line-off:line 18\n"
            "act:changes.exclude:b.txt\n"
            "expect:file:a.txt=partial\n"
            "expect:file:b.txt=none\n"
            "click:##summary\n"
            "type:Partial commit\n"
            "Ctrl+Enter\n"
            "wait:idle\n"
            "expect:banners~Committed \"Partial commit\"",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "log", "-1", "--format=%s"), "Partial commit"));
    const char* head = e2e_git(repo, &out, "show", "HEAD:a.txt");
    CHECKF(strstr(head, "line 02 changed") && strstr(head, "line 18\n") && !strstr(head, "line 18 changed"), "committed a.txt:\n%s", head);
    const char* st = e2e_git(repo, &out, "status", "--porcelain");
    CHECKF(strstr(st, " M a.txt") && strstr(st, "?? b.txt"), "status after the commit:\n%s", st);
    CHECK(e2e_num(&r, "changes") == 2);
    CHECK(!strcmp(e2e_str(&r, "selected_file"), "a.txt"));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_amend_undo, "e2e: amend + undo") {
    if (!e2e_gui_available("e2e amend + undo")) return;
    char repo[1024];
    e2e_repo("e2e-amend", true, repo, sizeof(repo));
    test_write(repo, "a.txt", "first\n");
    test_git(repo, "add", "a.txt", nullptr);
    test_git(repo, "commit", "-q", "-m", "Add a", nullptr);
    test_write(repo, "c.txt", "amended in\n");
    Vec<char> out = {};
    char parent[64];
    snprintf(parent, sizeof(parent), "%s", e2e_git(repo, &out, "rev-parse", "HEAD~1"));
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "click:Amend last commit\n"
            "wait:idle\n"
            "click:Amend last commit on main\n"
            "wait:idle\n"
            "expect:changes=0\n"
            "expect:banners~Committed \"Add a\"\n"
            "click:Undo\n"
            "wait:idle\n"
            "expect:changes=2",
            &r);
    // The amend made a commit "Add a" with c.txt; the undo went back to its parent, keeping everything staged.
    CHECK(!strcmp(e2e_git(repo, &out, "rev-parse", "HEAD"), parent));
    const char* reflog = e2e_git(repo, &out, "reflog", "--format=%gs");
    CHECKF(strstr(reflog, "commit (amend): Add a"), "reflog:\n%s", reflog);
    const char* st = e2e_git(repo, &out, "status", "--porcelain");
    CHECKF(strstr(st, "A  a.txt") && strstr(st, "A  c.txt"), "status after the undo:\n%s", st);
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_discard_lines, "e2e: discard selected lines") {
    if (!e2e_gui_available("e2e discard lines")) return;
    char repo[1024];
    two_hunk_repo("e2e-discard", repo, sizeof(repo));
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "act:changes.select:a.txt\n"
            "act:changes.exclude:a.txt\n"
            "act:changes.line-on:line 18\n"
            "act:changes.discard-lines\n"
            "until:dialog~Discard\n"
            "click:Discard changes\n"
            "wait:idle\n"
            "expect:changes=2",
            &r);
    Vec<char> text = {};
    test_read(repo, "a.txt", &text);
    CHECKF(text.data && strstr(text.data, "line 02 changed") && strstr(text.data, "line 18\n") && !strstr(text.data, "line 18 changed"),
           "a.txt after discarding line 18:\n%s", text.data ? text.data : "");
    CHECK(test_exists(repo, "b.txt"));
    vec_free(&text);
    e2e_free(&r);
}

TEST(test_e2e_stash_restore, "e2e: stash all + restore") {
    if (!e2e_gui_available("e2e stash + restore")) return;
    char repo[1024];
    two_hunk_repo("e2e-stash", repo, sizeof(repo));
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "Ctrl+Shift+S\n"
            "wait:idle\n"
            "expect:changes=0\n"
            "expect:our_stash=true\n"
            "expect:banners~stashed changes\n"
            "Ctrl+H\n"                          // the "Stashed changes" view (its Restore; the banner's is in e2e new branch)
            "expect:stash_view=true\n"
            "click:Restore\n"
            "wait:idle\n"
            "expect:our_stash=false\n"
            "expect:changes=2",
            &r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(repo, &out, "stash", "list"), ""));
    const char* st = e2e_git(repo, &out, "status", "--porcelain");
    CHECKF(strstr(st, "a.txt") && strstr(st, "?? b.txt"), "status after the restore:\n%s", st);
    vec_free(&out);
    e2e_free(&r);
}
