#include "test.h"
#include "git/repo.h"
#include <stdio.h>
#include <string.h>

static bool ends_with(const char* s, const char* suffix) {
    const size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !memcmp(s + a - b, suffix, b);
}

static bool is_sha(const char* s, u32 len) {
    if (strlen(s) != len) return false;
    for (u32 i = 0; i < len; ++i)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

static void head_sha(const char* dir, const char* rev, char* out, u32 cap) {
    Vec<char> o = {};
    test_git_out(dir, &o, "rev-parse", rev, nullptr);
    snprintf(out, cap, "%s", o.data ? o.data : "");
    vec_free(&o);
}

TEST(test_repo_open, "repo: open a normal repository (unicode path)") {
    char dir[1024];
    test_repo("repo_open_\xc3\xbcn\xc3\xaf", true, dir, sizeof(dir));
    GitRepoInfo info;
    Err err;
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECKF(ends_with(git_repo_str(&info, info.toplevel), "/repo_open_\xc3\xbcn\xc3\xaf"), "toplevel %s", git_repo_str(&info, info.toplevel));
    CHECK(ends_with(git_repo_str(&info, info.git_dir), "/repo_open_\xc3\xbcn\xc3\xaf/.git"));
    CHECK(!strcmp(git_repo_str(&info, info.git_dir), git_repo_str(&info, info.common_dir)));
    CHECK(!strcmp(git_repo_str(&info, info.head_ref), "refs/heads/main"));
    CHECK(!strcmp(git_repo_str(&info, info.branch), "main"));
    CHECK(is_sha(git_repo_str(&info, info.head_sha), 40));
    CHECK(!info.bare && !info.unborn && !info.detached && !info.shallow && !info.inside_git_dir);
    CHECK(info.object_format == GIT_OBJECT_SHA1);
    CHECK(info.prefix == 0);
    git_repo_info_free(&info);

    CHECK(!git_repo_open("Z:\\no\\such\\dir", &info, &err));
    CHECK(err.msg[0] != 0);
    git_repo_info_free(&info);
}

TEST(test_repo_unborn_detached, "repo: unborn and detached HEAD") {
    char dir[1024];
    test_repo("repo_unborn", false, dir, sizeof(dir));
    GitRepoInfo info;
    Err err;
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECK(info.unborn && !info.detached && info.head_sha == 0);
    CHECK(!strcmp(git_repo_str(&info, info.branch), "main"));
    git_repo_info_free(&info);

    test_repo("repo_detached", true, dir, sizeof(dir));
    char sha[128];
    head_sha(dir, "HEAD", sha, sizeof(sha));
    test_git(dir, "checkout", "-q", "--detach", nullptr);
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECK(info.detached && !info.unborn && info.branch == 0 && info.head_ref == 0);
    CHECK(!strcmp(git_repo_str(&info, info.head_sha), sha));
    git_repo_info_free(&info);
}

TEST(test_repo_bare_shallow_sha256, "repo: bare, shallow clone, sha256, linked worktree") {
    char dir[1024], src[1024], wt[1024];
    test_bare_repo("repo_bare", dir, sizeof(dir));
    GitRepoInfo info;
    Err err;
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECK(info.bare && info.toplevel == 0 && info.unborn);
    CHECK(ends_with(git_repo_str(&info, info.git_dir), "/repo_bare"));
    git_repo_info_free(&info);

    test_repo("repo_shallow_src", true, src, sizeof(src));
    test_write(src, "b.txt", "b\n");
    test_git(src, "add", "b.txt", nullptr);
    test_git(src, "commit", "-q", "-m", "second", nullptr);
    char url[1200];
    snprintf(url, sizeof(url), "file:///%s", src);
    for (char* p = url; *p; ++p)
        if (*p == '\\') *p = '/';
    test_dir("repo_shallow", dir, sizeof(dir));
    test_git(dir, "clone", "-q", "--depth", "1", url, ".", nullptr);
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECK(info.shallow && !info.bare);
    git_repo_info_free(&info);

    test_dir("repo_sha256", dir, sizeof(dir));
    test_git(dir, "init", "-q", "--object-format=sha256", nullptr);
    test_write(dir, "a.txt", "a\n");
    test_git(dir, "add", "a.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "a", nullptr);
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECK(info.object_format == GIT_OBJECT_SHA256);
    CHECK(is_sha(git_repo_str(&info, info.head_sha), 64));
    git_repo_info_free(&info);

    test_path(src, "..\\repo_wt", wt, sizeof(wt));
    test_git(src, "worktree", "add", "-q", "-b", "wtbranch", wt, nullptr);
    CHECKF(git_repo_open(wt, &info, &err), "%s", err.msg);
    CHECK(!strcmp(git_repo_str(&info, info.branch), "wtbranch"));
    CHECKF(strcmp(git_repo_str(&info, info.git_dir), git_repo_str(&info, info.common_dir)) != 0, "%s",
           git_repo_str(&info, info.git_dir));
    CHECK(ends_with(git_repo_str(&info, info.common_dir), "/repo_shallow_src/.git"));
    CHECK(ends_with(git_repo_str(&info, info.toplevel), "/repo_wt"));
    git_repo_info_free(&info);
}

TEST(test_repo_check, "repo: classify paths for 'add repository'") {
    char dir[1024], path[1200], plain[1024], bare[1024];
    test_repo("repo_check", true, dir, sizeof(dir));
    test_write(dir, "sub/deeper/f.txt", "x\n");
    u8 kind = 255;
    GitRepoInfo info;
    Err err;

    CHECK(git_repo_check(test_path(dir, "nope", path, sizeof(path)), &kind, &info, &err) && kind == GIT_PATH_MISSING);
    git_repo_info_free(&info);
    CHECK(git_repo_check(test_path(dir, "README.md", path, sizeof(path)), &kind, &info, &err) && kind == GIT_PATH_NOT_DIR);
    git_repo_info_free(&info);
    test_dir("repo_check_plain", plain, sizeof(plain));
    CHECKF(git_repo_check(plain, &kind, &info, &err) && kind == GIT_PATH_NOT_REPO, "kind %u %s", kind, err.msg);
    git_repo_info_free(&info);

    CHECK(git_repo_check(dir, &kind, &info, &err) && kind == GIT_PATH_REPO_ROOT);
    CHECK(ends_with(git_repo_str(&info, info.toplevel), "/repo_check"));
    git_repo_info_free(&info);

    CHECK(git_repo_check(test_path(dir, "sub/deeper", path, sizeof(path)), &kind, &info, &err) && kind == GIT_PATH_REPO_SUBDIR);
    CHECK(ends_with(git_repo_str(&info, info.toplevel), "/repo_check"));
    CHECK(!strcmp(git_repo_str(&info, info.prefix), "sub/deeper/"));
    git_repo_info_free(&info);

    CHECK(git_repo_check(test_path(dir, ".git", path, sizeof(path)), &kind, &info, &err) && kind == GIT_PATH_GIT_DIR);
    git_repo_info_free(&info);

    test_bare_repo("repo_check_bare", bare, sizeof(bare));
    CHECK(git_repo_check(bare, &kind, &info, &err) && kind == GIT_PATH_BARE);
    git_repo_info_free(&info);
}

TEST(test_repo_init, "repo: git init -b") {
    char root[1024], dir[1200];
    test_dir("repo_init", root, sizeof(root));
    Err err;
    CHECKF(git_init(test_path(root, "new repo", dir, sizeof(dir)), "trunk", &err), "%s", err.msg);
    GitRepoInfo info;
    CHECKF(git_repo_open(dir, &info, &err), "%s", err.msg);
    CHECK(info.unborn && !strcmp(git_repo_str(&info, info.branch), "trunk"));
    git_repo_info_free(&info);
    CHECK(git_init(test_path(root, "default", dir, sizeof(dir)), nullptr, &err));
    CHECK(!git_init(test_path(root, "bad", dir, sizeof(dir)), "-x", &err));
    CHECK(!git_init("", "main", &err));
}

// A repo with conflicting histories: main and feature both change line 2 of f.txt; feature has 2 commits.
static void conflict_repo(const char* name, char* dir, u32 cap) {
    test_repo(name, true, dir, cap);
    test_write(dir, "f.txt", "1\n2\n3\n");
    test_git(dir, "add", "f.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "base", nullptr);
    test_git(dir, "checkout", "-q", "-b", "feature", nullptr);
    test_write(dir, "f.txt", "1\nfeature\n3\n");
    test_git(dir, "commit", "-q", "-am", "feature 1", nullptr);
    test_write(dir, "g.txt", "g\n");
    test_git(dir, "add", "g.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "feature 2", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);
    test_write(dir, "f.txt", "1\nmain\n3\n");
    test_git(dir, "commit", "-q", "-am", "main change", nullptr);
}

static void run_expect_fail(const char* dir, const char* a, const char* b, const char* c = nullptr) {
    const char* args[3] = { a, b, c };
    ProcResult r;
    CHECKF(!git_simple(dir, args, c ? 3 : 2, &r), "git %s %s should have failed", a, b);
    proc_result_free(&r);
}

TEST(test_repo_state_ops, "repo: state of merge / rebase / cherry-pick / revert / bisect") {
    char dir[1024], feature[128], main_sha[128], f1[128];
    conflict_repo("repo_state", dir, sizeof(dir));
    head_sha(dir, "feature", feature, sizeof(feature));
    head_sha(dir, "main", main_sha, sizeof(main_sha));
    head_sha(dir, "feature~1", f1, sizeof(f1));
    GitRepoState s;
    Err err;

    CHECK(git_repo_state(dir, &s, &err) && s.op == GIT_OP_NONE && !s.bisecting);
    git_repo_state_free(&s);

    run_expect_fail(dir, "merge", "feature");
    CHECKF(git_repo_state(dir, &s, &err), "%s", err.msg);
    CHECK(s.op == GIT_OP_MERGE && !strcmp(git_state_str(&s, s.head), feature));
    CHECKF(strstr(git_state_str(&s, s.message), "Merge branch 'feature'") != nullptr, "%s", git_state_str(&s, s.message));
    git_repo_state_free(&s);
    test_git(dir, "merge", "--abort", nullptr);

    test_git(dir, "checkout", "-q", "feature", nullptr);
    run_expect_fail(dir, "rebase", "main");
    CHECKF(git_repo_state(dir, &s, &err), "%s", err.msg);
    CHECK(s.op == GIT_OP_REBASE);
    CHECKF(s.step == 1 && s.total == 2, "step %u/%u", s.step, s.total);
    CHECK(!strcmp(git_state_str(&s, s.onto), main_sha));
    CHECK(!strcmp(git_state_str(&s, s.orig_head), feature));
    CHECK(!strcmp(git_state_str(&s, s.head_name), "refs/heads/feature"));
    CHECK(!strcmp(git_state_str(&s, s.head), f1));
    git_repo_state_free(&s);
    test_git(dir, "rebase", "--abort", nullptr);
    test_git(dir, "checkout", "-q", "main", nullptr);

    run_expect_fail(dir, "cherry-pick", f1);
    CHECK(git_repo_state(dir, &s, &err) && s.op == GIT_OP_CHERRY_PICK && !strcmp(git_state_str(&s, s.head), f1));
    CHECK(s.message != 0);
    git_repo_state_free(&s);
    test_git(dir, "cherry-pick", "--abort", nullptr);

    // Reverting "base" conflicts with "main change" (both touch f.txt).
    run_expect_fail(dir, "revert", "--no-edit", "main~1");
    CHECK(git_repo_state(dir, &s, &err) && s.op == GIT_OP_REVERT && s.head != 0);
    git_repo_state_free(&s);
    test_git(dir, "revert", "--abort", nullptr);

    test_git(dir, "bisect", "start", nullptr);
    CHECK(git_repo_state(dir, &s, &err) && s.op == GIT_OP_NONE && s.bisecting);
    CHECK(!strcmp(git_state_str(&s, s.bisect_start), "main"));
    git_repo_state_free(&s);
    test_git(dir, "bisect", "reset", nullptr);
    CHECK(git_repo_state(dir, &s, &err) && !s.bisecting);
    git_repo_state_free(&s);
}

TEST(test_repo_state_files, "repo: state from canned git dir files (am, garbage)") {
    char dir[1024];
    test_dir("repo_state_fake", dir, sizeof(dir));
    test_write(dir, "rebase-apply/applying", "");
    test_write(dir, "rebase-apply/next", "3\n");
    test_write(dir, "rebase-apply/last", "7\n");
    GitRepoState s;
    Err err;
    CHECK(git_repo_state_read(dir, &s, &err));
    CHECK(s.op == GIT_OP_AM && s.step == 3 && s.total == 7);
    git_repo_state_free(&s);

    test_dir("repo_state_garbage", dir, sizeof(dir));
    test_write(dir, "MERGE_HEAD", "not a sha\n");
    test_write_bytes(dir, "MERGE_MSG", "msg\0hidden", 10);
    test_write(dir, "sequencer/todo", "pick 123\n");
    CHECK(git_repo_state_read(dir, &s, &err));
    CHECK(s.op == GIT_OP_MERGE && s.head == 0 && s.sequencer);
    CHECK(!strcmp(git_state_str(&s, s.message), "msg"));
    git_repo_state_free(&s);

    test_dir("repo_state_rebase", dir, sizeof(dir));
    test_write(dir, "rebase-merge/interactive", "");
    test_write(dir, "rebase-merge/msgnum", "99999999999\n");     // overflow -> 0
    test_write(dir, "rebase-merge/end", "x\n");
    test_write(dir, "rebase-merge/head-name", "detached HEAD\n");
    CHECK(git_repo_state_read(dir, &s, &err));
    CHECK(s.op == GIT_OP_REBASE && s.step == 0 && s.total == 0 && s.head_name == 0);
    git_repo_state_free(&s);

    CHECK(git_repo_state_read("Z:/no/such/git/dir", &s, &err) && s.op == GIT_OP_NONE);
    git_repo_state_free(&s);
    CHECK(!git_repo_state_read("", &s, &err));
}

TEST(test_repo_text_helpers, "repo: text buffer / string list / file read helpers") {
    Vec<char> t = {};
    CHECK(git_text_add(&t, "", 0) == 0);
    const u32 a = git_text_add_str(&t, "abc");
    const u32 b = git_text_add(&t, "xyz123", 3);
    CHECK(a && b && !strcmp(git_text_get(&t, a), "abc") && !strcmp(git_text_get(&t, b), "xyz"));
    CHECK(!strcmp(git_text_get(&t, 0), "") && !strcmp(git_text_get(&t, 1u << 30), ""));
    vec_free(&t);

    char dir[1024], path[1200];
    test_dir("repo_read", dir, sizeof(dir));
    test_write(dir, "f.bin", "0123456789");
    Vec<char> buf = {};
    bool trunc = false;
    CHECK(git_read_file(test_path(dir, "f.bin", path, sizeof(path)), 4, &buf, &trunc) && buf.count == 4 && trunc);
    CHECK(!strcmp(buf.data, "0123"));
    CHECK(git_read_file(path, 100, &buf, &trunc) && buf.count == 10 && !trunc);
    CHECK(!git_read_file(test_path(dir, "missing", path, sizeof(path)), 100, &buf));
    vec_free(&buf);
}

TEST(test_repo_single_facts, "repo: head branch / commit, object format, empty tree, git_out_line") {
    char dir[1024], v[128];
    bool unborn = true;
    Err err = {};
    test_repo("repo_facts", false, dir, sizeof(dir));
    CHECK(git_head_branch(dir, v, sizeof(v)) && !strcmp(v, "main"));     // unborn branches have a name too
    CHECK(git_head_commit(dir, v, sizeof(v), &unborn, &err) && unborn && v[0] == 0);
    test_write(dir, "a.txt", "a\n");
    test_git(dir, "add", "a.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "a", nullptr);
    Vec<char> head = {};
    test_git_out(dir, &head, "rev-parse", "HEAD", nullptr);
    CHECK(git_head_commit(dir, v, sizeof(v), &unborn, &err) && !unborn && head.data && !strcmp(v, head.data));
    test_git(dir, "switch", "-q", "--detach", "HEAD", nullptr);
    CHECK(!git_head_branch(dir, v, sizeof(v)) && v[0] == 0);
    vec_free(&head);
    u8 fmt = 9;
    CHECK(git_object_format(dir, &fmt, &err) && fmt == GIT_OBJECT_SHA1);
    CHECK(!strcmp(git_empty_tree_id(GIT_OBJECT_SHA1), "4b825dc642cb6eb9a060e54bf8d69288fbee4904"));
    CHECK(strlen(git_empty_tree_id(GIT_OBJECT_SHA256)) == 64);
    // Not a repository: errors, no crash.
    char none[1024];
    test_dir("repo_facts_none", none, sizeof(none));
    CHECK(!git_head_commit(none, v, sizeof(v), &unborn, &err) && !unborn && err.msg[0]);
    CHECK(!git_object_format(none, &fmt, &err));
    // git_out_line: too small a buffer / no output are failures with a message.
    const char* args[] = { "rev-parse", "HEAD" };
    CHECK(!git_out_line(dir, args, 2, v, 8, &err) && strstr(err.msg, "too long"));
    const char* quiet[] = { "rev-parse", "--quiet" };
    CHECK(!git_out_line(dir, quiet, 2, v, sizeof(v), &err) && strstr(err.msg, "printed nothing"));
}
