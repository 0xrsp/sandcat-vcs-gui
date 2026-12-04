// End-to-end: network operations against a local bare "origin" through the real GUI (e2e.h): fetch, pull, push,
// publish a branch; clone from a local path in the clone dialog.
#include "e2e.h"
#include <stdio.h>
#include <string.h>

// A bare origin with one commit on main (pushed from a seed repository).
static const char* seeded_origin(const char* name, char* buf, u32 cap) {
    char seed_name[128], seed[1024];
    test_bare_repo(name, buf, cap);
    snprintf(seed_name, sizeof(seed_name), "%s-seed", name);
    e2e_repo(seed_name, true, seed, sizeof(seed));
    test_git(seed, "push", "-q", buf, "main", nullptr);
    return buf;
}

static const char* clone_of(const char* origin, const char* name, char* buf, u32 cap) {
    test_dir(name, buf, cap);
    test_git(buf, "clone", "-q", origin, ".", nullptr);
    test_git(buf, "config", "user.name", "E2E Tester", nullptr);
    test_git(buf, "config", "user.email", "e2e@example.com", nullptr);
    return buf;
}

TEST(test_e2e_sync, "e2e: fetch, pull, push, publish branch (local origin)") {
    if (!e2e_gui_available("e2e sync")) return;
    char origin[1024], a[1024], b[1024];
    seeded_origin("e2e-sync-origin", origin, sizeof(origin));
    clone_of(origin, "e2e-sync-a", a, sizeof(a));
    clone_of(origin, "e2e-sync-b", b, sizeof(b));
    test_write(b, "remote.txt", "from b\n");
    test_git(b, "add", "remote.txt", nullptr);
    test_git(b, "commit", "-q", "-m", "Remote change", nullptr);
    test_git(b, "push", "-q", "origin", "main", nullptr);
    test_write(a, "local.txt", "from a\n");
    E2eRun r;
    e2e_run(a,
            "wait:idle\n"
            "Ctrl+Shift+T\n"                    // fetch
            "wait:idle\n"
            "expect:behind=1\n"
            "Ctrl+Shift+P\n"                    // pull
            "wait:idle\n"
            "expect:behind=0\n"
            "click:##summary\n"
            "type:Local change\n"
            "click:Commit 1 file to main\n"
            "wait:idle\n"
            "expect:ahead=1\n"
            "click:Push\n"                      // the toolbar row's Push (↑1)
            "wait:idle\n"
            "expect:ahead=0\n"
            "Ctrl+Shift+N\n"
            "until:dialog=Create a branch\n"
            "click:##name\n"
            "type:topic\n"
            "click:Create branch\n"
            "wait:idle\n"
            "expect:branch=topic\n"
            "click:Publish\n"                   // Push turns into Publish without an upstream
            "wait:idle\n"
            "expect:upstream=origin/topic",
            &r);
    Vec<char> out = {};
    char head[64];
    snprintf(head, sizeof(head), "%s", e2e_git(a, &out, "rev-parse", "main"));
    CHECK(!strcmp(e2e_git(origin, &out, "rev-parse", "main"), head));
    CHECK(!strcmp(e2e_git(origin, &out, "rev-parse", "topic"), head));
    CHECK(!strcmp(e2e_git(a, &out, "log", "-1", "--format=%s", "main"), "Local change"));
    CHECK(test_exists(a, "remote.txt"));
    CHECK(!strcmp(e2e_git(a, &out, "rev-parse", "--abbrev-ref", "topic@{upstream}"), "origin/topic"));
    vec_free(&out);
    e2e_free(&r);
}

TEST(test_e2e_clone_local, "e2e: clone from a local path in the clone dialog") {
    if (!e2e_gui_available("e2e clone")) return;
    char origin[1024], parent[1024], dest[1100];
    seeded_origin("e2e-clone-origin", origin, sizeof(origin));
    test_dir("e2e-clone-into", parent, sizeof(parent));
    test_path(parent, "cloned", dest, sizeof(dest));
    char script[4096];
    snprintf(script, sizeof(script),
             "wait:idle\n"
             "Ctrl+Shift+O\n"
             "until:dialog=Clone a repository\n"
             "click:URL\n"
             "click:##url\n"
             "type:%s\n"
             "click:##path\n"
             "type:%s\n"
             "click:Clone\n"
             "wait:idle\n"
             "until:repo_state=ready\n"
             "wait:idle\n"
             "expect:branch=main\n"
             "expect:dialogs.count=0",
             origin, dest);
    E2eRun r;
    e2e_run(nullptr, script, &r);
    Vec<char> out = {};
    CHECK(test_exists(dest, ".git"));
    CHECK(!strcmp(e2e_git(dest, &out, "log", "-1", "--format=%s"), "Initial commit"));
    CHECK(!strcmp(e2e_git(dest, &out, "remote", "get-url", "origin"), origin));
    CHECKF(strstr(e2e_str(&r, "repo"), "cloned") != nullptr, "the GUI opened %s", e2e_str(&r, "repo"));
    vec_free(&out);
    e2e_free(&r);
}
