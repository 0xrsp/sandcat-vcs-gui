#include "test.h"
#include "git/refs.h"
#include <string.h>

#define LIT(s) s, (u32)(sizeof(s) - 1)
#define RS "\x1e"

static const char BRANCHES[] =
    "refs/heads/main" RS "1111111111111111111111111111111111111111" RS "refs/remotes/origin/main" RS "origin/main" RS
    "origin" RS "ahead 2, behind 1" RS "*" RS "" RS "C:/repo" RS "1767225600 +0100" RS "Subject one" "\0\n"
    "refs/heads/gone-branch" RS "2222222222222222222222222222222222222222" RS "refs/remotes/origin/gb" RS "origin/gb" RS
    "origin" RS "gone" RS " " RS "" RS "" RS "1767225600 +0000" RS "s2" "\0\n"
    "refs/heads/feat/\xc3\xbcn\xc3\xaf" RS "3333333333333333333333333333333333333333" RS "" RS "" RS "" RS "" RS " " RS "" RS
    "" RS "1700000000 -0500" RS "" "\0\n"
    "refs/remotes/origin/HEAD" RS "1111111111111111111111111111111111111111" RS "" RS "" RS "" RS "" RS " " RS
    "refs/remotes/origin/main" RS "" RS "1767225600 +0000" RS "Subject one" "\0\n"
    "refs/remotes/origin/main" RS "1111111111111111111111111111111111111111" RS "" RS "" RS "" RS "" RS " " RS "" RS "" RS
    "1767225600 +0000" RS "Subject one" "\0\n";

TEST(test_refs_parse_branches, "refs: parse canned for-each-ref branches") {
    GitRefs r = {};
    Err err;
    CHECKF(git_branches_parse(LIT(BRANCHES), &r, &err), "%s", err.msg);
    CHECKF(r.branches.count == 4, "count %u", r.branches.count);
    CHECK(r.head == 0);
    const u32 m = git_refs_find(&r, "main", false);
    CHECK(m == 0);
    if (m == 0) {
        const GitBranch& b = r.branches.data[0];
        CHECK(b.is_head && !b.remote_branch && b.ahead == 2 && b.behind == 1 && !b.upstream_gone);
        CHECK(!strcmp(git_refs_str(&r, b.upstream_name), "origin/main") && !strcmp(git_refs_str(&r, b.remote), "origin"));
        CHECK(!strcmp(git_refs_str(&r, b.worktree), "C:/repo") && b.committer_tz == 60 && b.committer_time == 1767225600);
    }
    const u32 g = git_refs_find(&r, "gone-branch", false);
    CHECK(g != ~0u && r.branches.data[g].upstream_gone && !r.branches.data[g].is_head);
    const u32 f = git_refs_find(&r, "feat/\xc3\xbcn\xc3\xaf", false);
    CHECK(f != ~0u && r.branches.data[f].upstream == 0 && r.branches.data[f].committer_tz == -300);
    const u32 o = git_refs_find(&r, "origin/main", true);
    CHECK(o != ~0u && r.branches.data[o].remote_branch && !strcmp(git_refs_str(&r, r.branches.data[o].remote), "origin"));
    CHECK(git_refs_find(&r, "origin/HEAD", true) == ~0u);
    CHECK(r.remote_heads.count == 1 && !strcmp(git_refs_default_branch(&r, nullptr), "main"));
    CHECK(!strcmp(git_refs_default_branch(&r, "upstream"), "main"));   // no upstream HEAD: local main
    git_refs_free(&r);

    static const char bad[] = "refs/heads/x" RS "short" "\0\n" "garbage\0\n" "\0\n";
    CHECK(!git_branches_parse(LIT(bad), &r, &err));
    CHECK(r.branches.count == 0 && r.head == ~0u);
    git_refs_free(&r);
    for (u32 cut = 0; cut <= sizeof(BRANCHES) - 1; ++cut) {
        git_branches_parse(BRANCHES, cut, &r, nullptr);
        git_refs_free(&r);
    }
}

TEST(test_refs_parse_tags, "refs: parse canned tags") {
    static const char tags[] =
        "refs/tags/v2" RS "tag" RS "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" RS "1111111111111111111111111111111111111111" RS
        "1767225600 +0000" RS "Release 2" "\0\n"
        "refs/tags/v1" RS "commit" RS "2222222222222222222222222222222222222222" RS "" RS "1700000000 +0000" RS "commit subj" "\0\n";
    GitTags t = {};
    Err err;
    CHECKF(git_tags_parse(LIT(tags), &t, &err), "%s", err.msg);
    CHECK(t.tags.count == 2);
    if (t.tags.count == 2) {
        CHECK(t.tags.data[0].annotated && !strcmp(git_tags_str(&t, t.tags.data[0].sha), "1111111111111111111111111111111111111111"));
        CHECK(!strcmp(git_tags_str(&t, t.tags.data[0].tag_object), "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
        CHECK(!strcmp(git_tags_str(&t, t.tags.data[0].name), "v2") && t.tags.data[0].time == 1767225600);
        CHECK(!t.tags.data[1].annotated && t.tags.data[1].tag_object == 0 && !strcmp(git_tags_str(&t, t.tags.data[1].subject), "commit subj"));
    }
    git_tags_free(&t);
    t = {};
    CHECK(!git_tags_parse(LIT("refs/heads/oops" RS "commit" "\0\n"), &t, &err));
    git_tags_free(&t);
}

TEST(test_refs_recent_reflog, "refs: recent branches from canned reflog") {
    static const char reflog[] =
        "checkout: moving from feature to main\0"
        "commit: x\0"
        "checkout: moving from main to feature\0"
        "checkout: moving from 1234abcd to main\0"
        "checkout: moving from deleted to main\0"
        "checkout: moving from main to other\0"
        "checkout: moving from\0"
        "checkout: moving from a to \0";
    GitStrList existing = {};
    git_text_add(&existing.text, "", 0);
    static const char* const names[] = { "main", "feature", "other" };
    for (const char* n : names) vec_push(&existing.items, git_text_add_str(&existing.text, n));
    GitStrList out = {};
    git_recent_from_reflog(LIT(reflog), &existing, 10, &out);
    CHECK(out.items.count == 3);
    CHECK(!strcmp(git_str_list_get(&out, 0), "main") && !strcmp(git_str_list_get(&out, 1), "feature") &&
          !strcmp(git_str_list_get(&out, 2), "other"));
    git_str_list_free(&out);
    git_recent_from_reflog(LIT(reflog), &existing, 2, &out);
    CHECK(out.items.count == 2);
    git_str_list_free(&out);
    git_str_list_free(&existing);
}

TEST(test_refs_repo, "refs: branches, upstream ahead / behind / gone, default branch, tags, recent") {
    char origin[1024], dir[1024], other[1024];
    test_bare_repo("refs_origin", origin, sizeof(origin));
    test_repo("refs_repo", true, dir, sizeof(dir));
    test_git(dir, "remote", "add", "origin", origin, nullptr);
    test_git(dir, "push", "-q", "-u", "origin", "main", nullptr);
    test_dir("refs_other", other, sizeof(other));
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
    test_git(dir, "checkout", "-q", "-b", "tmp", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);
    test_git(dir, "branch", "-q", "-D", "tmp", nullptr);
    test_git(dir, "tag", "v1", "HEAD~1", nullptr);
    test_git(dir, "tag", "-a", "v2", "-m", "Release 2", nullptr);

    GitRefs r;
    Err err;
    CHECKF(git_branches(dir, &r, &err), "%s", err.msg);
    const u32 m = git_refs_find(&r, "main", false);
    CHECK(m != ~0u && r.head == m);
    if (m != ~0u) {
        const GitBranch& b = r.branches.data[m];
        CHECKF(b.ahead == 2 && b.behind == 1, "ahead %u behind %u", b.ahead, b.behind);
        CHECK(!strcmp(git_refs_str(&r, b.upstream_name), "origin/main") && !strcmp(git_refs_str(&r, b.subject), "mine 2"));
        CHECK(b.worktree != 0);
    }
    const u32 f = git_refs_find(&r, "feature", false);
    CHECK(f != ~0u && r.branches.data[f].upstream_gone && r.branches.data[f].worktree == 0);
    CHECK(git_refs_find(&r, "origin/main", true) != ~0u && git_refs_find(&r, "origin/feature", true) == ~0u);
    // (recent git creates refs/remotes/origin/HEAD on fetch: remote.<name>.followRemoteHEAD)
    CHECK(!strcmp(git_refs_default_branch(&r, nullptr), "main"));
    git_refs_free(&r);

    // The clone has refs/remotes/origin/HEAD.
    CHECK(git_branches(other, &r, &err) && r.remote_heads.count == 1);
    git_refs_free(&r);
    char def[64];
    CHECK(git_default_branch(other, "origin", def, sizeof(def), &err) && !strcmp(def, "main"));

    char solo[1024];
    test_repo("refs_master", false, solo, sizeof(solo));
    CHECK(git_default_branch(solo, nullptr, def, sizeof(def), &err) && !strcmp(def, ""));
    test_git(solo, "checkout", "-q", "-b", "master", nullptr);
    test_git(solo, "commit", "-q", "--allow-empty", "-m", "x", nullptr);
    CHECK(git_default_branch(solo, nullptr, def, sizeof(def), &err) && !strcmp(def, "master"));

    u32 ahead = 9, behind = 9;
    CHECKF(git_ahead_behind(dir, "main", "origin/main", &ahead, &behind, &err), "%s", err.msg);
    CHECK(ahead == 2 && behind == 1);
    CHECK(git_ahead_behind(dir, "origin/main", "main", &ahead, &behind, &err) && ahead == 1 && behind == 2);
    CHECK(!git_ahead_behind(dir, "main", "nope", &ahead, &behind, &err) && err.msg[0]);
    CHECK(!git_ahead_behind(dir, "--all", "main", &ahead, &behind, &err));

    GitTags t;
    CHECKF(git_tags(dir, &t, &err), "%s", err.msg);
    CHECK(t.tags.count == 2);
    Vec<char> head = {}, prev = {};
    test_git_out(dir, &head, "rev-parse", "HEAD", nullptr);
    test_git_out(dir, &prev, "rev-parse", "HEAD~1", nullptr);
    for (u32 i = 0; i < t.tags.count; ++i) {
        const GitTag& g = t.tags.data[i];
        if (!strcmp(git_tags_str(&t, g.name), "v2")) {
            CHECK(g.annotated && !strcmp(git_tags_str(&t, g.sha), head.data) && strcmp(git_tags_str(&t, g.tag_object), head.data));
            CHECK(!strcmp(git_tags_str(&t, g.subject), "Release 2"));
        } else {
            CHECK(!g.annotated && !strcmp(git_tags_str(&t, g.sha), prev.data));
        }
    }
    git_tags_free(&t);
    vec_free(&head);
    vec_free(&prev);

    GitStrList recent;
    CHECKF(git_recent_branches(dir, 5, &recent, &err), "%s", err.msg);
    CHECKF(recent.items.count == 2, "recent %u", recent.items.count);
    CHECK(!strcmp(git_str_list_get(&recent, 0), "main") && !strcmp(git_str_list_get(&recent, 1), "feature"));
    git_str_list_free(&recent);

    test_repo("refs_unborn", false, solo, sizeof(solo));
    CHECK(git_recent_branches(solo, 5, &recent, &err) && recent.items.count == 0);
    git_str_list_free(&recent);
    CHECK(git_branches(solo, &r, &err) && r.branches.count == 0 && r.head == ~0u);
    git_refs_free(&r);
}
