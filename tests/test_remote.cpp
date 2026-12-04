#include "test.h"
#include "git/git.h"
#include "git/remote.h"
#include <stdio.h>
#include <string.h>

namespace {

void file_url(const char* path, char* url, u32 cap) {
    snprintf(url, cap, "file:///%s", path);
    for (char* p = url; *p; ++p)
        if (*p == '\\') *p = '/';
}

void commit_file(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

// A bare "origin" whose main has README.md plus `files` files of incompressible text; url = file:// URL.
void make_origin(const char* name, u32 files, char* bare, u32 cap, char* url, u32 ucap) {
    char nm[128], seed[1024];
    snprintf(nm, sizeof(nm), "%s_origin", name);
    test_bare_repo(nm, bare, cap);
    snprintf(nm, sizeof(nm), "%s_seed", name);
    test_repo(nm, true, seed, sizeof(seed));
    if (files) {
        u32 s = 77;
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
    file_url(bare, url, ucap);
}

// A clone of url in a fresh test dir.
const char* make_clone(const char* name, const char* url, char* dir, u32 cap) {
    test_dir(name, dir, cap);
    test_git(dir, "clone", "-q", url, ".", nullptr);
    return dir;
}

bool out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
            const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    got '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

struct ProgRec {
    u32 calls;
    f32 last;
    std::atomic<bool>* cancel_on_first;
};

void prog_cb(void* user, f32 fraction, const char*) {
    ProgRec* r = (ProgRec*)user;
    ++r->calls;
    r->last = fraction;
    if (r->cancel_on_first) r->cancel_on_first->store(true);
}

} // namespace

TEST(test_remote_clone_progress, "remote clone with progress") {
    char bare[1024], url[1200], parent[1024], dst[1100];
    make_origin("rc", 300, bare, sizeof(bare), url, sizeof(url));
    test_dir("rc_parent", parent, sizeof(parent));
    snprintf(dst, sizeof(dst), "%s\\clone", parent);
    ProgRec rec = {};
    GitNetOpts net = {};
    net.progress = prog_cb;
    net.user = &rec;
    GitCloneOpts o = {};
    o.url = url;
    o.dir = dst;
    GitOpResult res;
    Err err = {};
    CHECKF(git_clone(&o, &net, &res, &err), "clone: %s", err.msg);
    CHECK(res.fail == GF_NONE);
    CHECKF(rec.calls > 3, "progress calls %u", rec.calls);
    CHECK(rec.last == 1.0f);
    CHECK(test_exists(dst, "README.md") && test_exists(dst, "data\\002\\f299.txt"));
    // Into an existing non-empty directory: refused, contents untouched.
    CHECK(!git_clone(&o, nullptr, &res, &err));
    CHECKF(res.fail == GF_EXISTS, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(test_exists(dst, "README.md"));
    // Branch option + a missing branch.
    snprintf(dst, sizeof(dst), "%s\\clone2", parent);
    o.branch = "no-such-branch";
    CHECK(!git_clone(&o, nullptr, &res, &err));
    CHECK(!test_exists(dst, ""));
    // Options smuggled in as a URL are refused.
    o.branch = nullptr;
    o.url = "--upload-pack=calc.exe";
    CHECK(!git_clone(&o, nullptr, &res, &err));
}

TEST(test_remote_clone_cancel, "remote clone cancel removes partial dir") {
    char bare[1024], url[1200], parent[1024], dst[1100];
    make_origin("rcc", 800, bare, sizeof(bare), url, sizeof(url));
    test_dir("rcc_parent", parent, sizeof(parent));
    snprintf(dst, sizeof(dst), "%s\\clone", parent);
    std::atomic<bool> cancel{ false };
    ProgRec rec = {};
    rec.cancel_on_first = &cancel;
    GitNetOpts net = {};
    net.progress = prog_cb;
    net.user = &rec;
    net.cancel = &cancel;
    GitCloneOpts o = {};
    o.url = url;
    o.dir = dst;
    GitOpResult res;
    Err err = {};
    CHECK(!git_clone(&o, &net, &res, &err));
    CHECKF(res.fail == GF_CANCELLED, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(rec.calls >= 1);
    CHECK(!test_exists(dst, ""));
    // Into an existing empty directory: emptied again, the directory itself kept.
    test_dir("rcc_parent\\empty", dst, sizeof(dst));
    cancel = false;
    rec.calls = 0;
    CHECK(!git_clone(&o, &net, &res, &err));
    CHECK(res.fail == GF_CANCELLED);
    CHECK(test_exists(dst, "") && !test_exists(dst, ".git"));
}

TEST(test_remote_push_upstream, "remote push + set-upstream") {
    char bare[1024], url[1200], a[1024];
    make_origin("rp", 0, bare, sizeof(bare), url, sizeof(url));
    make_clone("rp_a", url, a, sizeof(a));
    test_git(a, "switch", "-q", "-c", "feature", nullptr);
    commit_file(a, "f.txt", "feature\n", "feature commit");
    ProgRec rec = {};
    GitNetOpts net = {};
    net.progress = prog_cb;
    net.user = &rec;
    GitPushOpts po = {};
    po.remote = "origin";
    po.set_upstream = true;
    GitOpResult res;
    Err err = {};
    CHECKF(git_push(a, &po, &net, &res, &err), "push: %s", err.msg);
    CHECK(res.outcome == GO_DONE);
    CHECK(out_is(a, "origin/feature", "rev-parse", "--abbrev-ref", "feature@{u}"));
    CHECK(out_is(bare, "feature commit", "log", "-1", "--format=%s", "feature"));
    CHECK(git_push(a, &po, &net, &res, &err) && res.outcome == GO_UP_TO_DATE);
    // Different remote name.
    po.branch = "feature";
    po.remote_branch = "renamed";
    po.set_upstream = false;
    CHECK(git_push(a, &po, nullptr, &res, &err));
    CHECK(out_is(bare, "feature commit", "log", "-1", "--format=%s", "renamed"));
    // Detached HEAD with no branch given.
    test_git(a, "switch", "-q", "--detach", "HEAD", nullptr);
    po.branch = nullptr;
    po.remote_branch = nullptr;
    CHECK(!git_push(a, &po, nullptr, &res, &err));
    po.remote = "nosuchremote";
    po.branch = "feature";
    CHECK(!git_push(a, &po, nullptr, &res, &err));
    CHECKF(res.fail == GF_REPO_NOT_FOUND, "fail %s: %s", git_fail_name(res.fail), err.msg);
}

TEST(test_remote_fetch_pull, "remote fetch + pull fast-forward") {
    char bare[1024], url[1200], a[1024], b[1024];
    make_origin("rf", 0, bare, sizeof(bare), url, sizeof(url));
    make_clone("rf_a", url, a, sizeof(a));
    make_clone("rf_b", url, b, sizeof(b));
    commit_file(a, "a.txt", "from a\n", "a1");
    test_git(a, "push", "-q", "origin", "main", nullptr);
    test_git(a, "tag", "v1", nullptr);
    test_git(a, "push", "-q", "origin", "v1", nullptr);
    test_git(a, "push", "-q", "origin", "main:gone", nullptr);
    test_git(b, "fetch", "-q", nullptr);
    test_git(a, "push", "-q", "origin", ":gone", nullptr);

    GitFetchOpts fo = {};
    fo.remote = "origin";
    fo.prune = true;
    fo.tags = GFT_ALL;
    ProgRec rec = {};
    GitNetOpts net = {};
    net.progress = prog_cb;
    net.user = &rec;
    GitOpResult res;
    Err err = {};
    CHECKF(git_fetch(b, &fo, &net, &res, &err), "fetch: %s", err.msg);
    CHECK(out_is(b, "a1", "log", "-1", "--format=%s", "origin/main"));
    CHECK(out_is(b, "v1", "tag", "-l", "v1"));
    CHECK(out_is(b, "", "branch", "-r", "--list", "origin/gone"));
    fo = {};
    fo.all = true;
    CHECK(git_fetch(b, &fo, nullptr, &res, &err));

    GitPullOpts pl = {};
    CHECKF(git_pull(b, &pl, &net, &res, &err), "pull: %s", err.msg);
    CHECKF(res.outcome == GO_FAST_FORWARD, "outcome %s", git_outcome_name(res.outcome));
    CHECK(test_exists(b, "a.txt"));
    CHECK(git_pull(b, &pl, &net, &res, &err) && res.outcome == GO_UP_TO_DATE);
    pl.remote = "origin";
    pl.branch = "main";
    CHECK(git_pull(b, &pl, &net, &res, &err) && res.outcome == GO_UP_TO_DATE);
    // A branch without upstream.
    test_git(b, "switch", "-q", "-c", "local-only", nullptr);
    pl = {};
    CHECK(!git_pull(b, &pl, nullptr, &res, &err));
    CHECKF(res.fail == GF_NO_UPSTREAM, "fail %s: %s", git_fail_name(res.fail), err.msg);
}

TEST(test_remote_pull_diverged, "remote pull diverged -> distinct error, merge / rebase") {
    char bare[1024], url[1200], a[1024], b[1024];
    make_origin("rd", 0, bare, sizeof(bare), url, sizeof(url));
    make_clone("rd_a", url, a, sizeof(a));
    make_clone("rd_b", url, b, sizeof(b));
    commit_file(a, "a.txt", "from a\n", "a1");
    test_git(a, "push", "-q", "origin", "main", nullptr);
    commit_file(b, "b.txt", "from b\n", "b1");

    GitPullOpts pl = {};
    GitOpResult res;
    Err err = {};
    CHECK(!git_pull(b, &pl, nullptr, &res, &err));
    CHECKF(res.fail == GF_DIVERGED, "fail %s: %s", git_fail_name(res.fail), err.msg);
    pl.mode = GPULL_FF_ONLY;
    CHECK(!git_pull(b, &pl, nullptr, &res, &err));
    CHECKF(res.fail == GF_DIVERGED, "ff-only fail %s: %s", git_fail_name(res.fail), err.msg);
    // pull.ff=only from config is honoured too.
    test_git(b, "config", "pull.ff", "only", nullptr);
    pl.mode = GPULL_CONFIG;
    CHECK(!git_pull(b, &pl, nullptr, &res, &err) && res.fail == GF_DIVERGED);
    test_git(b, "config", "--unset", "pull.ff", nullptr);
    // pull.rebase=true from config -> rebased.
    test_git(b, "config", "pull.rebase", "true", nullptr);
    CHECKF(git_pull(b, &pl, nullptr, &res, &err), "pull rebase: %s", err.msg);
    CHECKF(res.outcome == GO_REBASED, "outcome %s", git_outcome_name(res.outcome));
    CHECK(out_is(b, "b1\na1", "log", "-2", "--format=%s"));
    test_git(b, "config", "--unset", "pull.rebase", nullptr);
    // Diverge again and merge explicitly.
    commit_file(a, "a2.txt", "a2\n", "a2");
    test_git(a, "push", "-q", "origin", "main", nullptr);
    commit_file(b, "b2.txt", "b2\n", "b2");
    pl.mode = GPULL_MERGE;
    CHECKF(git_pull(b, &pl, nullptr, &res, &err), "pull merge: %s", err.msg);
    CHECKF(res.outcome == GO_MERGED, "outcome %s", git_outcome_name(res.outcome));
    CHECK(test_git(b, "rev-parse", "-q", "--verify", "HEAD^2", nullptr));     // a merge commit
    // Conflicting pull: a state, not a failure.
    commit_file(a, "same.txt", "a version\n", "a3");
    test_git(a, "push", "-q", "origin", "main", nullptr);
    commit_file(b, "same.txt", "b version\n", "b3");
    CHECKF(git_pull(b, &pl, nullptr, &res, &err), "pull conflict: %s", err.msg);
    CHECK(res.outcome == GO_CONFLICTS);
    // A pull with unresolved conflicts fails distinctly.
    CHECK(!git_pull(b, &pl, nullptr, &res, &err));
    CHECKF(res.fail == GF_UNMERGED, "fail %s: %s", git_fail_name(res.fail), err.msg);
}

TEST(test_remote_push_rejected_lease, "remote push rejected + force-with-lease") {
    char bare[1024], url[1200], a[1024], b[1024];
    make_origin("rl", 0, bare, sizeof(bare), url, sizeof(url));
    make_clone("rl_a", url, a, sizeof(a));
    make_clone("rl_b", url, b, sizeof(b));
    commit_file(a, "a.txt", "from a\n", "a1");
    test_git(a, "push", "-q", "origin", "main", nullptr);
    commit_file(b, "b.txt", "from b\n", "b1");

    GitPushOpts po = {};
    po.remote = "origin";
    GitOpResult res;
    Err err = {};
    CHECK(!git_push(b, &po, nullptr, &res, &err));
    CHECKF(res.fail == GF_REJECTED, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECKF(strstr(err.msg, "[rejected]") != nullptr, "msg: %s", err.msg);

    // Lease from the remote-tracking ref that is stale (b never fetched a1) -> stale info.
    po.force_with_lease = true;
    CHECK(!git_push(b, &po, nullptr, &res, &err));
    CHECKF(res.fail == GF_STALE_LEASE, "fail %s: %s", git_fail_name(res.fail), err.msg);
    // Explicit wrong expectation -> stale too.
    Vec<char> old_sha = {};
    test_git_out(b, &old_sha, "rev-parse", "origin/main", nullptr);
    po.lease_sha = old_sha.data;
    CHECK(!git_push(b, &po, nullptr, &res, &err) && res.fail == GF_STALE_LEASE);
    // After fetching, the lease matches -> forced push succeeds and replaces a1.
    test_git(b, "fetch", "-q", nullptr);
    Vec<char> cur = {};
    test_git_out(b, &cur, "rev-parse", "origin/main", nullptr);
    po.lease_sha = cur.data;
    CHECKF(git_push(b, &po, nullptr, &res, &err), "lease push: %s", err.msg);
    CHECK(out_is(bare, "b1", "log", "-1", "--format=%s", "main"));
    vec_free(&old_sha);
    vec_free(&cur);
    // Plain lease (tracking ref current after the push) works as well.
    commit_file(b, "b2.txt", "b2\n", "b2");
    test_git(b, "commit", "-q", "--amend", "-m", "b2 amended", nullptr);
    po.lease_sha = nullptr;
    CHECKF(git_push(b, &po, nullptr, &res, &err), "lease push 2: %s", err.msg);
    // follow-tags pushes annotated tags reachable from the pushed commit.
    test_git(b, "tag", "-a", "-m", "rel", "v2", nullptr);
    commit_file(b, "b3.txt", "b3\n", "b3");
    po.force_with_lease = false;
    po.follow_tags = true;
    CHECKF(git_push(b, &po, nullptr, &res, &err), "follow-tags: %s", err.msg);
    CHECK(out_is(bare, "v2", "tag", "-l", "v2"));
}

TEST(test_remote_config, "remote add / rename / set-url / remove") {
    char dir[1024];
    test_repo("rcfg", true, dir, sizeof(dir));
    GitOpResult res;
    Err err = {};
    CHECK(git_remote_add(dir, "up", "https://example.com/a/b.git", &res, &err));
    CHECK(!git_remote_add(dir, "up", "https://example.com/a/c.git", &res, &err));
    CHECKF(res.fail == GF_EXISTS, "fail %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(git_remote_set_url(dir, "up", "https://example.com/x/y.git", false, &res, &err));
    CHECK(git_remote_set_url(dir, "up", "https://example.com/push/y.git", true, &res, &err));
    CHECK(out_is(dir, "https://example.com/x/y.git", "remote", "get-url", "up"));
    CHECK(out_is(dir, "https://example.com/push/y.git", "remote", "get-url", "--push", "up"));
    CHECK(git_remote_rename(dir, "up", "upstream", &res, &err));
    CHECK(out_is(dir, "https://example.com/x/y.git", "remote", "get-url", "upstream"));
    CHECK(git_remote_remove(dir, "upstream", &res, &err));
    CHECK(out_is(dir, "", "remote"));
    CHECK(!git_remote_remove(dir, "upstream", &res, &err));
    CHECK(!git_remote_add(dir, "-x", "https://example.com/a/b.git", &res, &err));
}
