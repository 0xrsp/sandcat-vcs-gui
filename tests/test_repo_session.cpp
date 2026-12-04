// app/repo_logic.cpp (compiled into the tests by cmake/tests_app.cmake): refresh coalescing, debounce, watcher filter.
#include "app/repo_logic.h"
#include "test.h"

TEST(test_repo_gate, "repo session: refresh triggers coalesce (one in flight + one pending)") {
    RepoRefreshGate g = {};
    CHECK(repo_gate_request(&g));       // idle: start
    CHECK(!repo_gate_request(&g));      // running: pending
    CHECK(!repo_gate_request(&g));      // still one pending, not two
    CHECK(repo_gate_done(&g));          // the pending one starts
    CHECK(g.in_flight && !g.pending);
    CHECK(!repo_gate_done(&g));         // nothing pending: idle
    CHECK(!g.in_flight);
    CHECK(repo_gate_request(&g));
    repo_gate_reset(&g);
    CHECK(!g.in_flight && !g.pending);
    CHECK(repo_gate_request(&g));
}

TEST(test_repo_debounce, "repo session: file events debounce") {
    RepoDebounce d = {};
    CHECK(!repo_debounce_fire(&d, 10.0, 0.3));
    CHECK(repo_debounce_wait(&d, 10.0, 0.3) < 0.0);
    repo_debounce_event(&d, 10.0);
    repo_debounce_event(&d, 10.2);      // burst extends the quiet period
    CHECK(!repo_debounce_fire(&d, 10.4, 0.3));
    CHECK(repo_debounce_wait(&d, 10.4, 0.3) > 0.0);
    CHECK(repo_debounce_fire(&d, 10.6, 0.3));
    CHECK(!repo_debounce_fire(&d, 11.0, 0.3));     // once per burst
}

TEST(test_repo_watch_filter, "repo session: watcher path filter") {
    CHECK(repo_watch_relevant("src/main.cpp"));
    CHECK(repo_watch_relevant("README.md"));
    CHECK(repo_watch_relevant("dir\\file.txt"));
    CHECK(repo_watch_relevant(".gitignore"));
    CHECK(repo_watch_relevant(".github/workflows/ci.yml"));
    CHECK(repo_watch_relevant(".git/HEAD"));
    CHECK(repo_watch_relevant(".git\\index"));
    CHECK(repo_watch_relevant(".git/refs/heads/main"));
    CHECK(repo_watch_relevant(".git/refs/remotes/origin/feature/x"));
    CHECK(repo_watch_relevant(".git/packed-refs"));
    CHECK(repo_watch_relevant(".git/MERGE_HEAD"));
    CHECK(repo_watch_relevant(".git/FETCH_HEAD"));
    CHECK(repo_watch_relevant(".git/rebase-merge/msgnum"));
    CHECK(repo_watch_relevant(".GIT/head"));
    CHECK(!repo_watch_relevant(".git"));
    CHECK(!repo_watch_relevant(".git/"));
    CHECK(!repo_watch_relevant(".git/objects/ab/cdef"));
    CHECK(!repo_watch_relevant(".git/logs/HEAD"));
    CHECK(!repo_watch_relevant(".git/index.lock"));
    CHECK(!repo_watch_relevant(".git/refs/heads/main.lock"));
    CHECK(!repo_watch_relevant(".git/COMMIT_EDITMSG"));
    CHECK(!repo_watch_relevant(".git/fsmonitor--daemon/cookies/1"));
    CHECK(!repo_watch_relevant("sub/.git/index"));
    CHECK(!repo_watch_relevant("vendor/lib/.git"));
    CHECK(repo_watch_relevant("sub/.gitmodules"));
    CHECK(repo_watch_relevant("my.git.txt"));
    CHECK(!repo_watch_relevant(""));
}
