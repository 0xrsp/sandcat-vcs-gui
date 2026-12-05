// app/toolbar_logic.cpp + app/github_logic.cpp (compiled in by cmake/tests_toolbar.cmake): sync button states and
// transitions against a local bare "origin", clone / add / create, branch operations, forks with a local "parent",
// publish to a local bare remote, repository settings, and the pure GitHub helpers. Nothing here talks to GitHub.
#include "app/github_logic.h"
#include "app/toolbar_logic.h"
#include "gh/gh.h"
#include "git/config.h"
#include "git/refs.h"
#include "git/stash.h"
#include "git/status.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

namespace {

void tbt_file_url(const char* path, char* url, u32 cap) {
    snprintf(url, cap, "file:///%s", path);
    for (char* p = url; *p; ++p)
        if (*p == '\\') *p = '/';
}

void tbt_commit(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

// A bare origin whose main has README.md (+ `files` incompressible files); url = its file:// URL.
void tbt_origin(const char* name, u32 files, char* bare, u32 cap, char* url, u32 ucap) {
    char nm[128], seed[1024];
    snprintf(nm, sizeof(nm), "%s_origin", name);
    test_bare_repo(nm, bare, cap);
    snprintf(nm, sizeof(nm), "%s_seed", name);
    test_repo(nm, true, seed, sizeof(seed));
    if (files) {
        u32 s = 91;
        char text[1100], rel[64];
        for (u32 i = 0; i < files; ++i) {
            for (u32 k = 0; k < 1024; ++k) {
                s = s * 1664525u + 1013904223u;
                text[k] = "0123456789abcdef"[(s >> 20) & 15];
            }
            text[1024] = 0;
            snprintf(rel, sizeof(rel), "data/%03u/f%u.txt", i / 100, i);
            test_write(seed, rel, text);
        }
        test_git(seed, "add", "-A", nullptr);
        test_git(seed, "commit", "-q", "-m", "data", nullptr);
    }
    test_git(seed, "push", "-q", bare, "main", nullptr);
    tbt_file_url(bare, url, ucap);
}

const char* tbt_clone(const char* name, const char* url, char* dir, u32 cap) {
    test_dir(name, dir, cap);
    test_git(dir, "clone", "-q", url, ".", nullptr);
    return dir;
}

// The sync button state of a repository as the toolbar computes it from a snapshot.
TbSync tbt_sync(const char* repo, TbSyncInput* in_out = nullptr) {
    GitStatus st = {};
    GitStatusOpts so;
    Err e = {};
    TbSyncInput in = {};
    if (git_status(repo, &so, &st, &e)) {
        in.has_upstream = st.upstream != 0;
        in.upstream_gone = in.has_upstream && !st.has_ab;
        in.detached = st.detached;
        in.initial = st.initial;
        in.has_ab = st.has_ab;
        in.ahead = st.ahead;
        in.behind = st.behind;
    } else {
        fprintf(stderr, "    status: %s\n", e.msg);
    }
    git_status_free(&st);
    GitRemotes rm = {};
    if (git_remotes(repo, &rm, nullptr)) in.remote_count = rm.remotes.count;
    git_remotes_free(&rm);
    if (in_out) *in_out = in;
    return tb_sync_state(&in);
}

TbSyncReq tbt_req(const char* repo, u8 op, const char* branch = "main") {
    TbSyncReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", repo);
    r.op = op;
    snprintf(r.remote, sizeof(r.remote), "origin");
    snprintf(r.branch, sizeof(r.branch), "%s", branch);
    return r;
}

bool tbt_out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
                const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    got '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

bool tbt_ref_exists(const char* dir, const char* ref) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, "for-each-ref", "--format=%(refname)", ref, nullptr) && o.data && !strcmp(o.data, ref);
    vec_free(&o);
    return ok;
}

struct TbtProg {
    u32 calls;
    f32 last;
    std::atomic<bool>* cancel_on_first;
};

void tbt_prog(void* user, f32 fraction, const char*) {
    TbtProg* p = (TbtProg*)user;
    ++p->calls;
    p->last = fraction;
    if (p->cancel_on_first) p->cancel_on_first->store(true);
}

}  // namespace

// ---- pure ------------------------------------------------------------------------------------------------------------

TEST(test_tb_sync_state, "toolbar: sync button state") {
    TbSyncInput in = {};
    CHECK(tb_sync_state(&in).kind == TBS_PUBLISH_REPO);
    in.remote_count = 1;
    CHECK(tb_sync_state(&in).kind == TBS_PUBLISH_BRANCH);
    in.detached = true;
    CHECK(tb_sync_state(&in).kind == TBS_FETCH);
    in.detached = false;
    in.initial = true;
    CHECK(tb_sync_state(&in).kind == TBS_FETCH);
    in.initial = false;
    in.has_upstream = true;
    in.upstream_gone = true;
    CHECK(tb_sync_state(&in).kind == TBS_PUBLISH_BRANCH);
    in.upstream_gone = false;
    in.has_ab = true;
    CHECK(tb_sync_state(&in).kind == TBS_FETCH);
    in.ahead = 2;
    TbSync s = tb_sync_state(&in);
    CHECK(s.kind == TBS_PUSH && !s.diverged);
    in.behind = 3;
    s = tb_sync_state(&in);
    CHECK(s.kind == TBS_PULL && s.diverged);
    in.ahead = 0;
    s = tb_sync_state(&in);
    CHECK(s.kind == TBS_PULL && !s.diverged);
    CHECK(tb_sync_state(nullptr).kind == TBS_NONE);
}

TEST(test_tb_names, "toolbar: branch / folder names, clone input, paths") {
    CHECK(tb_branch_name_valid("main"));
    CHECK(tb_branch_name_valid("feature/x-1"));
    CHECK(tb_branch_name_valid("fix.2"));
    static const char* const bad[] = { "", "-x", "a b", "a..b", "a/", "/a", "a//b", "a.", "x.lock", "a/.b", "a/b.lock/c", "a@{1}",
                                       "@", "HEAD", "a~1", "a^", "a:b", "a?", "a*", "a[", "a\\b", "\x01x" };
    for (const char* b : bad) CHECKF(!tb_branch_name_valid(b), "accepted '%s'", b);
    char out[256];
    static const char* const cases[][2] = {
        { "my new branch", "my-new-branch" }, { "  lead", "lead" }, { "a..b", "a-b" }, { "fix: thing?", "fix-thing" },
        { "feature//x", "feature/x" },        { "x.lock", "x" },     { "-x-", "x" },     { "a/.hidden", "a/-hidden" },
        { "ends.", "ends" },                  { "a@{b", "a@-b" },    { "dir.lock/b", "dir-lock/b" },
    };
    for (const auto& c : cases) {
        tb_branch_name_sanitize(c[0], out, sizeof(out));
        CHECKF(!strcmp(out, c[1]), "sanitize '%s' -> '%s', want '%s'", c[0], out, c[1]);
        CHECKF(tb_branch_name_valid(out), "sanitized '%s' invalid", out);
    }
    tb_branch_name_sanitize("...", out, sizeof(out));
    CHECK(!out[0]);

    CHECK(tb_folder_name_valid("my-repo"));
    CHECK(tb_folder_name_valid("a.b c"));
    static const char* const bad_dirs[] = { "", ".", "..", "a:b", "a/b", "a\\b", "a?", "x.", "x ", "CON", "nul.txt", "com1" };
    for (const char* b : bad_dirs) CHECKF(!tb_folder_name_valid(b), "accepted folder '%s'", b);

    char url[600], name[128];
    CHECK(tb_clone_input("octocat/Hello-World", nullptr, url, sizeof(url), name, sizeof(name)));
    CHECK(!strcmp(url, "https://github.com/octocat/Hello-World.git") && !strcmp(name, "Hello-World"));
    CHECK(tb_clone_input("  o/r.git ", "ghe.example.com", url, sizeof(url), name, sizeof(name)));
    CHECK(!strcmp(url, "https://ghe.example.com/o/r.git") && !strcmp(name, "r"));
    CHECK(tb_clone_input("https://github.com/cli/cli", nullptr, url, sizeof(url), name, sizeof(name)));
    CHECK(!strcmp(url, "https://github.com/cli/cli") && !strcmp(name, "cli"));
    CHECK(tb_clone_input("git@github.com:o/repo.git", nullptr, url, sizeof(url), name, sizeof(name)));
    CHECK(!strcmp(name, "repo"));
    CHECK(tb_clone_input("C:\\src\\thing.git\\", nullptr, url, sizeof(url), name, sizeof(name)));
    CHECK(!strcmp(name, "thing"));
    CHECK(tb_clone_input("file:///C:/x/y/proj", nullptr, url, sizeof(url), name, sizeof(name)));
    CHECK(!strcmp(name, "proj"));
    CHECK(!tb_clone_input("   ", nullptr, url, sizeof(url), name, sizeof(name)));
    CHECK(!tb_clone_input("--upload-pack=x", nullptr, url, sizeof(url), name, sizeof(name)));

    char p[64];
    snprintf(p, sizeof(p), "C:/a/b/");
    CHECK(!strcmp(tb_path_native(p), "C:\\a\\b"));
    snprintf(p, sizeof(p), "C:\\");
    CHECK(!strcmp(tb_path_native(p), "C:\\"));
    CHECK(tb_path_join("C:\\a\\", "x", p, sizeof(p)) && !strcmp(p, "C:\\a\\x"));
    CHECK(tb_path_join("C:\\a", "x", p, sizeof(p)) && !strcmp(p, "C:\\a\\x"));
    CHECK(!strcmp(tb_path_leaf("C:\\a\\leaf\\", p, sizeof(p)), "leaf"));
}

TEST(test_tb_repo_order, "toolbar: repository list grouped by owner") {
    const TbRepoKey keys[] = { { "zeta", "b" }, { "", "local" }, { "Alpha", "z" }, { "alpha", "a" }, { nullptr, "another" }, { "zeta", "A" } };
    u32 order[6];
    u8 section[6];
    const char* names[8];
    const u32 n = tb_repo_order(keys, 6, order, section, names, 8);
    CHECK(n == 3);
    CHECK(!_stricmp(names[0], "alpha") && !strcmp(names[1], "zeta") && !strcmp(names[2], "Other"));
    static const u32 want[] = { 3, 2, 5, 0, 4, 1 };
    static const u8 want_sec[] = { 0, 0, 1, 1, 2, 2 };
    for (u32 i = 0; i < 6; ++i) CHECKF(order[i] == want[i] && section[i] == want_sec[i], "row %u: %u/%u", i, order[i], section[i]);
    CHECK(tb_repo_order(keys, 6, order, section, names, 1) == 1 && section[5] == 0);   // capped: one shared section
}

// ---- add / create / clone -------------------------------------------------------------------------------------------

TEST(test_tb_add_check, "toolbar: add existing repository / subfolder / non-repository") {
    char repo[1024], sub[1100], plain[1024], missing[1100];
    test_repo("tb_add", true, repo, sizeof(repo));
    test_write(repo, "src/deep/x.txt", "x");
    test_path(repo, "src\\deep", sub, sizeof(sub));
    test_dir("tb_add_plain", plain, sizeof(plain));
    snprintf(missing, sizeof(missing), "%s\\nope", plain);
    TbAddCheck c;
    Err e = {};
    char leaf[64];
    // (The temp path may be an 8.3 short name while git answers with the long one: compare the folder name.)
    CHECKF(tb_add_check(repo, &c, &e), "%s", e.msg);
    CHECK(c.kind == GIT_PATH_REPO_ROOT && !_stricmp(tb_path_leaf(c.toplevel, leaf, sizeof(leaf)), "tb_add"));
    CHECK(tb_add_check(sub, &c, &e) && c.kind == GIT_PATH_REPO_SUBDIR);
    CHECKF(!_stricmp(tb_path_leaf(c.toplevel, leaf, sizeof(leaf)), "tb_add"), "toplevel %s", c.toplevel);
    CHECK(strchr(c.toplevel, '/') == nullptr);
    CHECK(tb_add_check(plain, &c, &e) && c.kind == GIT_PATH_NOT_REPO);
    CHECK(tb_add_check(missing, &c, &e) && c.kind == GIT_PATH_MISSING);
}

TEST(test_tb_create_repo, "toolbar: create a new repository") {
    char parent[1024], dir[1100];
    test_dir("tb_create", parent, sizeof(parent));
    TbCreateReq r = {};
    snprintf(r.parent, sizeof(r.parent), "%s", parent);
    snprintf(r.name, sizeof(r.name), "with readme");
    snprintf(r.description, sizeof(r.description), "A test repository.");
    r.readme = true;
    r.gitignore = 1;
    bool created = false;
    Err e = {};
    CHECKF(tb_create_repo(&r, dir, sizeof(dir), &created, &e), "%s", e.msg);
    CHECK(created);
    CHECK(test_exists(dir, "README.md") && test_exists(dir, ".gitignore"));
    CHECK(tbt_out_is(dir, "Initial commit", "log", "-1", "--format=%s"));
    CHECK(tbt_out_is(dir, "main", "branch", "--show-current"));
    Vec<char> text = {};
    CHECK(test_read(dir, "README.md", &text) && !strcmp(text.data, "# with readme\n\nA test repository.\n"));
    vec_free(&text);
    // Again in the same place: refused (already a repository).
    CHECK(!tb_create_repo(&r, dir, sizeof(dir), &created, &e) && !created);
    // No README / .gitignore: an unborn repository.
    snprintf(r.name, sizeof(r.name), "empty");
    r.readme = false;
    r.gitignore = 0;
    CHECKF(tb_create_repo(&r, dir, sizeof(dir), &created, &e), "%s", e.msg);
    TbSyncInput in;
    CHECK(tbt_sync(dir, &in).kind == TBS_PUBLISH_REPO && in.initial);
    // An existing non-repository folder with files: init there, README kept.
    snprintf(r.name, sizeof(r.name), "existing");
    char ex[1100];
    tb_path_join(parent, "existing", ex, sizeof(ex));
    test_write(ex, "README.md", "mine\n");
    r.readme = true;
    CHECKF(tb_create_repo(&r, dir, sizeof(dir), &created, &e), "%s", e.msg);
    CHECK(test_read(dir, "README.md", &text) && !strcmp(text.data, "mine\n"));
    vec_free(&text);
    // Bad names.
    snprintf(r.name, sizeof(r.name), "a:b");
    CHECK(!tb_create_repo(&r, dir, sizeof(dir), &created, &e) && !created);
}

TEST(test_tb_clone, "toolbar: clone with progress, cancel, origin urls") {
    char bare[1024], url[1200], parent[1024];
    tbt_origin("tb_clone", 300, bare, sizeof(bare), url, sizeof(url));
    test_dir("tb_clone_dst", parent, sizeof(parent));
    TbCloneReq r = {};
    snprintf(r.url, sizeof(r.url), "%s", url);
    snprintf(r.dir, sizeof(r.dir), "%s\\nested\\proj", parent);     // missing parent folders are created
    TbtProg prog = {};
    std::atomic<bool> cancel{ false };
    GitOpResult res;
    Err e = {};
    CHECKF(tb_clone(&r, &cancel, tbt_prog, &prog, &res, &e), "%s", e.msg);
    CHECKF(prog.calls > 2, "progress calls %u", prog.calls);
    CHECK(test_exists(r.dir, "README.md"));
    CHECK(tbt_sync(r.dir).kind == TBS_FETCH);
    // origin URL of listed repositories (missing ones: "").
    char paths[2][1024], urls[2][512];
    snprintf(paths[0], sizeof(paths[0]), "%s", r.dir);
    snprintf(paths[1], sizeof(paths[1]), "%s\\missing", parent);
    tb_read_origin_urls(paths, 2, urls, nullptr);
    CHECKF(!strcmp(urls[0], url), "origin %s", urls[0]);
    CHECK(!urls[1][0]);
    // Cancelled at the first progress line: nothing left behind.
    char big_bare[1024], big_url[1200];
    tbt_origin("tb_clone_big", 900, big_bare, sizeof(big_bare), big_url, sizeof(big_url));
    snprintf(r.url, sizeof(r.url), "%s", big_url);
    snprintf(r.dir, sizeof(r.dir), "%s\\cancelled", parent);
    TbtProg p2 = {};
    p2.cancel_on_first = &cancel;
    CHECK(!tb_clone(&r, &cancel, tbt_prog, &p2, &res, &e));
    CHECKF(res.fail == GF_CANCELLED, "fail %s", git_fail_name(res.fail));
    CHECK(!test_exists(r.dir, ""));
}

// ---- sync ------------------------------------------------------------------------------------------------------------

TEST(test_tb_sync_transitions, "toolbar: publish branch, push, fetch, pull") {
    char bare[1024], url[1200], a[1024], b[1024];
    tbt_origin("tb_sync", 0, bare, sizeof(bare), url, sizeof(url));
    tbt_clone("tb_sync_a", url, a, sizeof(a));
    tbt_clone("tb_sync_b", url, b, sizeof(b));
    CHECK(tbt_sync(a).kind == TBS_FETCH);
    GitOpResult res;
    Err e = {};
    std::atomic<bool> cancel{ false };

    // A new branch: publish it.
    test_git(a, "switch", "-q", "-c", "feature", nullptr);
    CHECK(tbt_sync(a).kind == TBS_PUBLISH_BRANCH);
    TbSyncReq r = tbt_req(a, TBO_PUBLISH_BRANCH, "feature");
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_sync(a).kind == TBS_FETCH);
    CHECK(tbt_out_is(a, "origin/feature", "rev-parse", "--abbrev-ref", "feature@{upstream}"));

    // Ahead -> push.
    tbt_commit(a, "f.txt", "1\n", "f1");
    TbSyncInput in;
    CHECK(tbt_sync(a, &in).kind == TBS_PUSH && in.ahead == 1);
    r = tbt_req(a, TBO_PUSH, "feature");
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_sync(a).kind == TBS_FETCH);

    // B pushes to main; A (on main) fetches -> behind -> pull.
    tbt_commit(b, "b.txt", "b\n", "b1");
    test_git(b, "push", "-q", "origin", "main", nullptr);
    test_git(a, "switch", "-q", "main", nullptr);
    CHECK(tbt_sync(a).kind == TBS_FETCH);
    r = tbt_req(a, TBO_FETCH);
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_sync(a, &in).kind == TBS_PULL && in.behind == 1 && !in.ahead);
    r = tbt_req(a, TBO_PULL);
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECKF(res.outcome == GO_FAST_FORWARD, "outcome %s", git_outcome_name(res.outcome));
    CHECK(tbt_sync(a).kind == TBS_FETCH && test_exists(a, "b.txt"));

    // The remote branch deleted elsewhere: upstream gone -> publish branch again.
    test_git(b, "push", "-q", "origin", "--delete", "feature", nullptr);
    test_git(a, "switch", "-q", "feature", nullptr);
    r = tbt_req(a, TBO_FETCH, "feature");
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_sync(a).kind == TBS_PUBLISH_BRANCH);

    // Fetching an "upstream" remote too (forks).
    test_git(a, "remote", "add", "upstream", url, nullptr);
    r = tbt_req(a, TBO_FETCH, "feature");
    r.fetch_upstream_too = true;
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_ref_exists(a, "refs/remotes/upstream/main"));
}

TEST(test_tb_diverged, "toolbar: diverged pull (merge / rebase), rejected push, force-with-lease") {
    char bare[1024], url[1200], a[1024], b[1024];
    tbt_origin("tb_div", 0, bare, sizeof(bare), url, sizeof(url));
    tbt_clone("tb_div_a", url, a, sizeof(a));
    tbt_clone("tb_div_b", url, b, sizeof(b));
    GitOpResult res;
    Err e = {};
    std::atomic<bool> cancel{ false };
    tbt_commit(b, "b.txt", "b\n", "b1");
    test_git(b, "push", "-q", "origin", "main", nullptr);
    tbt_commit(a, "a.txt", "a\n", "a1");
    // Push before fetching: rejected.
    TbSyncReq r = tbt_req(a, TBO_PUSH);
    CHECK(!tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e));
    CHECKF(res.fail == GF_REJECTED, "fail %s", git_fail_name(res.fail));
    r = tbt_req(a, TBO_FETCH);
    CHECK(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e));
    TbSyncInput in;
    TbSync s = tbt_sync(a, &in);
    CHECK(s.kind == TBS_PULL && s.diverged && in.ahead == 1 && in.behind == 1);
    // Pull without a mode: git refuses -> the dialog offers merge / rebase.
    r = tbt_req(a, TBO_PULL);
    r.pull_mode = GPULL_CONFIG;
    CHECK(!tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e));
    CHECKF(res.fail == GF_DIVERGED, "fail %s: %s", git_fail_name(res.fail), e.msg);
    r.pull_mode = GPULL_REBASE;
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(res.outcome == GO_REBASED);
    s = tbt_sync(a, &in);
    CHECK(s.kind == TBS_PUSH && !s.diverged && in.ahead == 1);
    r = tbt_req(a, TBO_PUSH);
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);

    // Merge variant in B.
    tbt_commit(b, "b2.txt", "b\n", "b2");
    r = tbt_req(b, TBO_FETCH);
    CHECK(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e));
    r = tbt_req(b, TBO_PULL);
    r.pull_mode = GPULL_MERGE;
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECKF(res.outcome == GO_MERGED, "outcome %s", git_outcome_name(res.outcome));
    CHECK(tbt_out_is(b, "1", "rev-list", "--count", "--min-parents=2", "HEAD"));
    r = tbt_req(b, TBO_PUSH);
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);

    // Amend a pushed commit in A: diverged, force push with the lease of the remote sha we know.
    r = tbt_req(a, TBO_FETCH);
    tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e);
    r = tbt_req(a, TBO_PULL);
    r.pull_mode = GPULL_FF_ONLY;
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    test_git(a, "commit", "-q", "--amend", "-m", "amended", nullptr);
    s = tbt_sync(a);
    CHECK(s.kind == TBS_PULL && s.diverged);
    Vec<char> lease = {};
    test_git_out(a, &lease, "rev-parse", "origin/main", nullptr);
    // Someone else pushed meanwhile (B), A hasn't fetched: the lease protects their work.
    tbt_commit(b, "b3.txt", "b\n", "b3");
    test_git(b, "pull", "-q", "--no-rebase", "origin", "main", nullptr);
    test_git(b, "push", "-q", "origin", "main", nullptr);
    r = tbt_req(a, TBO_FORCE_PUSH);
    snprintf(r.lease_sha, sizeof(r.lease_sha), "%s", lease.data ? lease.data : "");
    CHECK(!tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e));
    CHECKF(res.fail == GF_STALE_LEASE, "fail %s: %s", git_fail_name(res.fail), e.msg);
    // After fetching, the lease is the new remote sha: force push goes through.
    r = tbt_req(a, TBO_FETCH);
    tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e);
    lease.count = 0;
    test_git_out(a, &lease, "rev-parse", "origin/main", nullptr);
    r = tbt_req(a, TBO_FORCE_PUSH);
    snprintf(r.lease_sha, sizeof(r.lease_sha), "%s", lease.data ? lease.data : "");
    CHECKF(tb_sync_run(&r, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_sync(a).kind == TBS_FETCH);
    vec_free(&lease);
}

// ---- branches ----------------------------------------------------------------------------------------------------------

static TbBranchReq tbt_branch(const char* repo, u8 op, const char* name) {
    TbBranchReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", repo);
    r.op = op;
    snprintf(r.name, sizeof(r.name), "%s", name);
    return r;
}

TEST(test_tb_branch_ops, "toolbar: new / rename / delete (+remote) / switch with leave / bring") {
    char bare[1024], url[1200], a[1024];
    tbt_origin("tb_br", 0, bare, sizeof(bare), url, sizeof(url));
    tbt_clone("tb_br_a", url, a, sizeof(a));
    std::atomic<bool> cancel{ false };
    GitOpResult res;
    Err e = {};

    // New branch from the current one, bringing uncommitted changes.
    test_write(a, "README.md", "changed\n");
    TbBranchReq r = tbt_branch(a, TBB_NEW, "topic");
    r.dirty = GDM_BRING;
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(tbt_out_is(a, "topic", "branch", "--show-current"));
    CHECK(tbt_out_is(a, " M README.md", "status", "--porcelain"));

    // New branch from main, leaving the changes on topic (stashed for it).
    r = tbt_branch(a, TBB_NEW, "other");
    snprintf(r.start, sizeof(r.start), "main");
    r.dirty = GDM_LEAVE;
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(res.outcome == GO_STASHED);
    CHECK(tbt_out_is(a, "", "status", "--porcelain"));
    GitStashList sl = {};
    CHECK(git_stash_list(a, &sl, &e) && git_stash_find_ours(&sl, "topic") >= 0);
    git_stash_list_free(&sl);
    // Invalid names are refused before git runs.
    r = tbt_branch(a, TBB_NEW, "bad name");
    CHECK(!tb_branch_run(&r, &cancel, &res, &e));

    // Switch back to topic (clean) and rename it.
    r = tbt_branch(a, TBB_SWITCH, "topic");
    r.switch_kind = GSW_BRANCH;
    r.dirty = GDM_LEAVE;
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    r = tbt_branch(a, TBB_RENAME, "topic2");
    snprintf(r.old_name, sizeof(r.old_name), "topic");
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(tbt_out_is(a, "topic2", "branch", "--show-current"));

    // Publish topic2 with a commit, then delete it while it is current: switches to main first, not fully merged
    // without force, then forced, with its remote branch.
    tbt_commit(a, "t.txt", "t\n", "t1");
    TbSyncReq sr = tbt_req(a, TBO_PUBLISH_BRANCH, "topic2");
    CHECKF(tb_sync_run(&sr, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    test_git(a, "branch", "-q", "--unset-upstream", "topic2", nullptr);     // -d checks merged into HEAD, not upstream
    r = tbt_branch(a, TBB_DELETE, "topic2");
    snprintf(r.switch_first, sizeof(r.switch_first), "main");
    snprintf(r.remote, sizeof(r.remote), "origin");
    r.delete_remote = true;
    CHECK(!tb_branch_run(&r, &cancel, &res, &e));
    CHECKF(res.fail == GF_NOT_FULLY_MERGED, "fail %s: %s", git_fail_name(res.fail), e.msg);
    CHECK(tbt_out_is(a, "main", "branch", "--show-current"));
    r.switch_first[0] = 0;
    r.force = true;
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(!tbt_ref_exists(a, "refs/heads/topic2"));
    CHECK(!tbt_ref_exists(bare, "refs/heads/topic2"));

    // A remote-only branch: switching creates the tracking branch.
    test_git(a, "push", "-q", "origin", "main:remote-only", nullptr);
    test_git(a, "fetch", "-q", "origin", nullptr);
    r = tbt_branch(a, TBB_SWITCH, "origin/remote-only");
    r.switch_kind = GSW_TRACK;
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(tbt_out_is(a, "remote-only", "branch", "--show-current"));
    CHECK(tbt_out_is(a, "origin/remote-only", "rev-parse", "--abbrev-ref", "@{upstream}"));
}

TEST(test_tb_merge_family, "toolbar: merge, squash merge, rebase, update from default") {
    char bare[1024], url[1200], a[1024], b[1024];
    tbt_origin("tb_mg", 0, bare, sizeof(bare), url, sizeof(url));
    tbt_clone("tb_mg_a", url, a, sizeof(a));
    tbt_clone("tb_mg_b", url, b, sizeof(b));
    std::atomic<bool> cancel{ false };
    GitOpResult res;
    Err e = {};
    // Squash merge: one commit on main with the feature's changes.
    test_git(a, "switch", "-q", "-c", "feat", nullptr);
    tbt_commit(a, "f1.txt", "1\n", "f1");
    tbt_commit(a, "f2.txt", "2\n", "f2");
    test_git(a, "switch", "-q", "main", nullptr);
    TbBranchReq r = tbt_branch(a, TBB_SQUASH, "feat");
    Vec<char> gd = {};
    test_git_out(a, &gd, "rev-parse", "--absolute-git-dir", nullptr);
    snprintf(r.git_dir, sizeof(r.git_dir), "%s", gd.data ? gd.data : "");
    vec_free(&gd);
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(res.outcome == GO_MERGED);
    CHECK(tbt_out_is(a, "2", "rev-list", "--count", "HEAD"));       // README + the squash commit
    CHECK(test_exists(a, "f1.txt") && test_exists(a, "f2.txt"));
    CHECK(tbt_out_is(a, "", "status", "--porcelain"));
    // Plain merge (fast-forward) of another branch.
    test_git(a, "switch", "-q", "-c", "ff", nullptr);
    tbt_commit(a, "ff.txt", "x\n", "ff1");
    test_git(a, "switch", "-q", "main", nullptr);
    r = tbt_branch(a, TBB_MERGE, "ff");
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(res.outcome == GO_FAST_FORWARD);
    // Rebase feat onto main.
    test_git(a, "switch", "-q", "feat", nullptr);
    r = tbt_branch(a, TBB_REBASE, "main");
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(res.outcome == GO_REBASED);
    CHECK(tbt_out_is(a, "0", "rev-list", "--count", "feat..main"));
    // Update from default: origin/main moves on (B), A on feat merges it after fetching.
    tbt_commit(b, "b.txt", "b\n", "b1");
    test_git(b, "push", "-q", "origin", "main", nullptr);
    r = tbt_branch(a, TBB_UPDATE_DEFAULT, "");
    snprintf(r.remote, sizeof(r.remote), "origin");
    snprintf(r.remote_branch, sizeof(r.remote_branch), "main");
    r.fetch_first = true;
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECKF(res.outcome == GO_MERGED, "outcome %s", git_outcome_name(res.outcome));
    CHECK(test_exists(a, "b.txt"));
    // A conflicting merge stops as a state, not a failure.
    tbt_commit(a, "c.txt", "a side\n", "ca");
    test_git(a, "switch", "-q", "main", nullptr);
    tbt_commit(a, "c.txt", "main side\n", "cm");
    r = tbt_branch(a, TBB_MERGE, "feat");
    CHECKF(tb_branch_run(&r, &cancel, &res, &e), "%s", e.msg);
    CHECK(res.outcome == GO_CONFLICTS);
}

// ---- forks, publish, settings -------------------------------------------------------------------------------------------

TEST(test_tb_fork_upstream, "toolbar: fork upstream remote + fork behaviour (local parent)") {
    char parent[1024], purl[1200], fork_bare[1024], furl[1200], dir[1024];
    tbt_origin("tb_fork_parent", 0, parent, sizeof(parent), purl, sizeof(purl));
    test_bare_repo("tb_fork_fork", fork_bare, sizeof(fork_bare));
    test_git(fork_bare, "fetch", "-q", parent, "main:main", nullptr);
    tbt_file_url(fork_bare, furl, sizeof(furl));
    TbCloneReq c = {};
    snprintf(c.url, sizeof(c.url), "%s", furl);
    test_dir("tb_fork_clone", dir, sizeof(dir));
    snprintf(c.dir, sizeof(c.dir), "%s\\fork", dir);
    std::atomic<bool> cancel{ false };
    GitOpResult res;
    Err e = {};
    CHECKF(tb_clone(&c, &cancel, nullptr, nullptr, &res, &e), "%s", e.msg);
    // The parent gets a commit the fork doesn't have.
    char seed[1024];
    tbt_clone("tb_fork_seed2", purl, seed, sizeof(seed));
    tbt_commit(seed, "p.txt", "p\n", "parent change");
    test_git(seed, "push", "-q", "origin", "main", nullptr);
    CHECKF(tb_fork_add_upstream(c.dir, purl, true, nullptr, &e), "%s", e.msg);
    CHECK(tbt_ref_exists(c.dir, "refs/remotes/upstream/main"));
    CHECK(tbt_out_is(c.dir, "1", "rev-list", "--count", "main..upstream/main"));
    CHECKF(tb_fork_add_upstream(c.dir, purl, false, nullptr, &e), "same URL again: %s", e.msg);
    CHECK(!tb_fork_add_upstream(c.dir, furl, false, nullptr, &e));        // "upstream" points elsewhere
    // Behaviour in the repository's config.
    u8 b = 9;
    CHECK(tb_fork_behavior_get(c.dir, &b, &e) && b == TBF_UNSET);
    CHECK(tb_fork_behavior_set(c.dir, TBF_PARENT, &e));
    CHECK(tb_fork_behavior_get(c.dir, &b, &e) && b == TBF_PARENT);
    CHECK(tbt_out_is(c.dir, "parent", "config", "--local", "lwgh.forkBehavior"));
    CHECK(tb_fork_behavior_set(c.dir, TBF_SELF, &e) && tb_fork_behavior_get(c.dir, &b, &e) && b == TBF_SELF);
    CHECK(tb_fork_behavior_set(c.dir, TBF_UNSET, &e) && tb_fork_behavior_get(c.dir, &b, &e) && b == TBF_UNSET);
    CHECK(tb_fork_behavior_parse("Parent") == TBF_PARENT && tb_fork_behavior_parse("x") == TBF_UNSET);
}

TEST(test_tb_publish, "toolbar: publish to a (local) new remote, existing origin") {
    char repo[1024], bare[1024], url[1200], bare2[1024], url2[1200];
    test_repo("tb_pub", true, repo, sizeof(repo));
    test_bare_repo("tb_pub_remote", bare, sizeof(bare));
    tbt_file_url(bare, url, sizeof(url));
    CHECK(tbt_sync(repo).kind == TBS_PUBLISH_REPO);
    Err e = {};
    GitOpResult res;
    CHECKF(tb_publish_precheck(repo, false, &e), "%s", e.msg);
    CHECKF(tb_publish_remote(repo, url, false, "main", nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_sync(repo).kind == TBS_FETCH);
    CHECK(tbt_ref_exists(bare, "refs/heads/main"));
    CHECK(tbt_out_is(repo, "origin/main", "rev-parse", "--abbrev-ref", "main@{upstream}"));
    // Now origin exists: refused unless replacing.
    CHECK(!tb_publish_precheck(repo, false, &e));
    test_bare_repo("tb_pub_remote2", bare2, sizeof(bare2));
    tbt_file_url(bare2, url2, sizeof(url2));
    CHECK(!tb_publish_remote(repo, url2, false, "main", nullptr, &res, &e) && res.fail == GF_EXISTS);
    CHECK(tb_publish_precheck(repo, true, &e));
    CHECKF(tb_publish_remote(repo, url2, true, "main", nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_out_is(repo, url2, "remote", "get-url", "origin"));
    CHECK(tbt_ref_exists(bare2, "refs/heads/main"));
    // Unborn repository: only the remote is added.
    char empty[1024], bare3[1024], url3[1200];
    test_repo("tb_pub_empty", false, empty, sizeof(empty));
    test_bare_repo("tb_pub_remote3", bare3, sizeof(bare3));
    tbt_file_url(bare3, url3, sizeof(url3));
    CHECKF(tb_publish_remote(empty, url3, false, "", nullptr, &res, &e), "%s", e.msg);
    CHECK(tbt_out_is(empty, url3, "remote", "get-url", "origin"));
}

TEST(test_tb_settings, "toolbar: repository settings load / apply") {
    char repo[1024];
    test_repo("tb_set", true, repo, sizeof(repo));
    test_git(repo, "remote", "add", "origin", "https://example.com/o/r.git", nullptr);
    TbRepoSettings was = {}, want = {};
    Err e = {};
    CHECKF(tb_settings_load(repo, &was, &e), "%s", e.msg);
    CHECK(was.has_origin && !strcmp(was.origin_url, "https://example.com/o/r.git") && !was.has_upstream);
    CHECK(!was.name[0] && !was.gitignore.count);
    CHECK(tb_settings_load(repo, &want, &e));
    snprintf(want.origin_url, sizeof(want.origin_url), "https://example.com/o/r2.git");
    snprintf(want.upstream_url, sizeof(want.upstream_url), "https://example.com/p/r.git");
    want.fork_behavior = TBF_SELF;
    snprintf(want.name, sizeof(want.name), "Local Name");
    snprintf(want.email, sizeof(want.email), "local@example.com");
    const char* ign = "build/\n*.tmp\n";
    vec_reserve(&want.gitignore, 64);
    memcpy(want.gitignore.data, ign, strlen(ign) + 1);
    want.gitignore.count = (u32)strlen(ign);
    CHECKF(tb_settings_apply(repo, &was, &want, &e), "%s", e.msg);
    TbRepoSettings now = {};
    CHECK(tb_settings_load(repo, &now, &e));
    CHECK(!strcmp(now.origin_url, want.origin_url) && now.has_upstream && !strcmp(now.upstream_url, want.upstream_url));
    CHECK(now.fork_behavior == TBF_SELF && !strcmp(now.name, "Local Name") && !strcmp(now.email, "local@example.com"));
    CHECK(now.gitignore.count && !strcmp(now.gitignore.data, ign));
    // Emptying: upstream removed, identity unset; unchanged .gitignore not rewritten.
    TbRepoSettings again = {};
    CHECK(tb_settings_load(repo, &again, &e));
    again.upstream_url[0] = 0;
    again.name[0] = again.email[0] = 0;
    CHECKF(tb_settings_apply(repo, &now, &again, &e), "%s", e.msg);
    TbRepoSettings last = {};
    CHECK(tb_settings_load(repo, &last, &e));
    CHECK(!last.has_upstream && !last.name[0] && !last.email[0] && last.gitignore.count);
    tb_settings_free(&was);
    tb_settings_free(&want);
    tb_settings_free(&now);
    tb_settings_free(&again);
    tb_settings_free(&last);
}

// ---- GitHub helpers -------------------------------------------------------------------------------------------------

TEST(test_ghl_helpers, "github logic: PR target, parent URL, checks texts and polling") {
    GhRemoteUrl o;
    CHECK(gh_remote_url_parse("https://github.com/me/proj.git", &o));
    GhRepoInfo info = {};
    snprintf(info.repo.owner, sizeof(info.repo.owner), "me");
    snprintf(info.repo.name, sizeof(info.repo.name), "proj");
    snprintf(info.repo.default_branch, sizeof(info.repo.default_branch), "dev");
    GhlPrTarget t;
    CHECK(ghl_pr_target(&o, &info, TBF_PARENT, &t));      // not a fork: origin itself
    CHECK(!t.to_parent && !strcmp(t.base_owner, "me") && !strcmp(t.base_branch, "dev") && !strcmp(t.head_owner, "me"));
    info.fork = info.has_parent = true;
    snprintf(info.parent.owner, sizeof(info.parent.owner), "up");
    snprintf(info.parent.name, sizeof(info.parent.name), "project");
    snprintf(info.parent.default_branch, sizeof(info.parent.default_branch), "main");
    snprintf(info.parent.clone_url, sizeof(info.parent.clone_url), "https://github.com/up/project.git");
    snprintf(info.parent.ssh_url, sizeof(info.parent.ssh_url), "git@github.com:up/project.git");
    CHECK(ghl_pr_target(&o, &info, TBF_PARENT, &t) && t.to_parent && !strcmp(t.base_owner, "up") && !strcmp(t.name, "project"));
    char url[600];
    CHECK(ghl_pr_compare_url(&t, "my/feature", url, sizeof(url)));
    CHECKF(!strcmp(url, "https://github.com/up/project/compare/main...me:my/feature?expand=1"), "%s", url);
    CHECK(ghl_pr_target(&o, &info, TBF_SELF, &t) && !t.to_parent && !strcmp(t.base_owner, "me") && !strcmp(t.base_branch, "dev"));
    CHECK(ghl_pr_target(&o, &info, TBF_UNSET, &t) && !t.to_parent);
    CHECK(ghl_pr_target(&o, nullptr, TBF_PARENT, &t) && !strcmp(t.base_owner, "me") && !t.base_branch[0]);
    CHECK(ghl_pr_compare_url(&t, "x", url, sizeof(url)) && strstr(url, "/compare/main...me:x"));
    CHECK(!ghl_pr_compare_url(&t, "", url, sizeof(url)));
    char nm[128];
    CHECK(!strcmp(ghl_repo_name_sanitize("My Project!", nm, sizeof(nm)), "My-Project-"));
    CHECK(!strcmp(ghl_repo_name_sanitize("ok_name-1.2", nm, sizeof(nm)), "ok_name-1.2"));
    CHECK(!strcmp(ghl_repo_name_sanitize("caf\xC3\xA9 bar", nm, sizeof(nm)), "caf-bar"));
    CHECK(!ghl_repo_name_sanitize("..", nm, sizeof(nm))[0]);
    char pu[600];
    CHECK(!strcmp(ghl_parent_url("https://github.com/me/proj.git", &info.parent, pu, sizeof(pu)), "https://github.com/up/project.git"));
    CHECK(!strcmp(ghl_parent_url("git@github.com:me/proj.git", &info.parent, pu, sizeof(pu)), "git@github.com:up/project.git"));
    CHECK(!strcmp(ghl_parent_url("ssh://git@github.com/me/proj.git", &info.parent, pu, sizeof(pu)), "git@github.com:up/project.git"));
    // The API's URLs are never used: a hostile server's UNC path / transport can't become "upstream".
    GhRepoRef evil = info.parent;
    snprintf(evil.clone_url, sizeof(evil.clone_url), "\\\\evil@80\\share\\r.git");
    snprintf(evil.ssh_url, sizeof(evil.ssh_url), "file:///C:/x");
    CHECK(!strcmp(ghl_parent_url("https://ghe.corp/me/proj.git", &evil, pu, sizeof(pu)), "https://ghe.corp/up/project.git"));
    snprintf(evil.owner, sizeof(evil.owner), "..");
    CHECK(!ghl_parent_url("https://github.com/me/proj.git", &evil, pu, sizeof(pu))[0]);

    CHECK(ghl_checks_due(false, GH_OUT_NONE, false, false, 0, 0, 45));
    CHECK(!ghl_checks_due(false, GH_OUT_NONE, true, true, 0, 0, 45));
    CHECK(!ghl_checks_due(true, GH_OUT_SUCCESS, false, true, 100, 0, 45));
    CHECK(!ghl_checks_due(true, GH_OUT_PENDING, false, true, 30, 0, 45));
    CHECK(!ghl_checks_due(true, GH_OUT_PENDING, false, false, 100, 0, 45));
    CHECK(ghl_checks_due(true, GH_OUT_PENDING, false, true, 100, 0, 45));

    GhChecks c = {};
    char buf[128];
    CHECK(!strcmp(ghl_checks_summary(&c, buf, sizeof(buf)), "No checks"));
    for (u32 i = 0; i < 3; ++i) vec_push(&c.checks, GhCheck{});
    c.n_success = 2;
    c.n_pending = 1;
    CHECK(!strcmp(ghl_checks_summary(&c, buf, sizeof(buf)), "1 of 3 checks running"));
    c.n_pending = 0;
    c.n_failure = 1;
    CHECK(!strcmp(ghl_checks_summary(&c, buf, sizeof(buf)), "1 of 3 checks failed"));
    c.n_failure = 0;
    c.n_success = 3;
    CHECK(!strcmp(ghl_checks_summary(&c, buf, sizeof(buf)), "All 3 checks passed"));
    c.n_success = 2;
    c.n_neutral = 1;
    CHECK(!strcmp(ghl_checks_summary(&c, buf, sizeof(buf)), "2 of 3 checks passed"));
    vec_free(&c.checks);

    CHECK(!strcmp(ghl_check_duration("2026-01-01T00:00:00Z", "2026-01-01T00:01:23Z", 0, buf, sizeof(buf)), "1m 23s"));
    CHECK(!strcmp(ghl_check_duration("2026-01-01T00:00:00Z", "", gh_parse_time("2026-01-01T00:00:45Z"), buf, sizeof(buf)), "45s"));
    CHECK(!strcmp(ghl_check_duration("2026-01-01T00:00:00Z", "2026-01-01T02:05:00Z", 0, buf, sizeof(buf)), "2h 5m"));
    CHECK(!ghl_check_duration("", "", 0, buf, sizeof(buf))[0]);
    GhCheck k = {};
    k.status = GH_CS_IN_PROGRESS;
    CHECK(!strcmp(ghl_check_state_text(&k), "In progress"));
    k.conclusion = GH_CC_FAILURE;
    CHECK(!strcmp(ghl_check_state_text(&k), "Failed"));
}

TEST(test_ghl_avatar, "github logic: avatar URL (login checked) and image signatures") {
    char url[128];
    CHECK(ghl_avatar_url("octo-Cat9", 36, url, sizeof(url)));
    CHECK(!strcmp(url, "https://avatars.githubusercontent.com/octo-Cat9?s=36"));
    CHECK(!ghl_avatar_url("", 36, url, sizeof(url)) && !url[0]);
    CHECK(!ghl_avatar_url(nullptr, 36, url, sizeof(url)));
    CHECK(!ghl_avatar_url("a/../b", 36, url, sizeof(url)) && !url[0]);
    CHECK(!ghl_avatar_url("a?x=1", 36, url, sizeof(url)));
    CHECK(!ghl_avatar_url("a b", 36, url, sizeof(url)));
    CHECK(!ghl_avatar_url("o\xC3\xA9", 36, url, sizeof(url)));
    CHECK(!ghl_avatar_url("0123456789012345678901234567890123456789", 36, url, sizeof(url)));      // 40
    CHECK(ghl_avatar_url("012345678901234567890123456789012345678", 36, url, sizeof(url)));        // 39
    CHECK(!ghl_avatar_url("octocat", 36, url, 20) && !url[0]);                                      // doesn't fit

    CHECK(ghl_image_kind((const u8*)"\x89PNG\r\n\x1A\n....", 12) == GHL_IMG_PNG);
    CHECK(ghl_image_kind((const u8*)"\xFF\xD8\xFF\xE0", 4) == GHL_IMG_JPEG);
    CHECK(ghl_image_kind((const u8*)"GIF89a..", 8) == GHL_IMG_GIF);
    CHECK(ghl_image_kind((const u8*)"\x89PNG", 4) == GHL_IMG_NONE);
    CHECK(ghl_image_kind((const u8*)"<html>", 6) == GHL_IMG_NONE);
    CHECK(ghl_image_kind(nullptr, 0) == GHL_IMG_NONE);
}
