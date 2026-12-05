// app/repo_logic.cpp (compiled into the tests by cmake/tests_app.cmake): refresh coalescing, debounce, watcher filter
// (snapshot builds: tests/test_perf.cpp).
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

TEST(test_repo_watch_parts, "repo session: watcher paths -> snapshot parts") {
    const u32 refs = RP_STATUS | RP_BRANCHES | RP_UNPUSHED;
    CHECK(repo_watch_parts("src/main.cpp") == RP_STATUS);
    CHECK(repo_watch_parts(".gitignore") == RP_STATUS);
    CHECK(repo_watch_parts(".git/index") == RP_STATUS);
    CHECK(repo_watch_parts(".git/HEAD") == (refs | RP_RECENT | RP_WORKTREES));
    CHECK(repo_watch_parts(".git\\refs\\heads\\feature\\x") == refs);
    CHECK(repo_watch_parts(".git/refs/remotes/origin/main") == refs);
    CHECK(repo_watch_parts(".git/refs/heads") == 0);
    CHECK(repo_watch_parts(".git/refs/tags/v1") == RP_TAGS);
    CHECK(repo_watch_parts(".git/packed-refs") == (refs | RP_TAGS));
    CHECK(repo_watch_parts(".git/refs/stash") == RP_STASH);
    CHECK(repo_watch_parts(".git/logs/refs/stash") == RP_STASH);
    CHECK(repo_watch_parts(".git/config") == (refs | RP_REMOTES | RP_IDENTITY));
    CHECK(repo_watch_parts(".git/info/exclude") == RP_STATUS);
    CHECK(repo_watch_parts(".git/FETCH_HEAD") == RP_FILES);
    CHECK(repo_watch_parts(".git/MERGE_HEAD") == (RP_FILES | RP_STATUS));
    CHECK(repo_watch_parts(".git/rebase-merge/done") == (RP_FILES | RP_STATUS));
    CHECK(repo_watch_parts(".git/refs/prefetch/remotes/origin/main") == 0);     // git maintenance
    CHECK(repo_watch_parts(".git/refs/notes/commits") == 0);
    CHECK(repo_watch_parts(".git/logs/refs/heads/main") == 0);
    CHECK(repo_watch_parts(".git/config.lock") == 0);
    CHECK(repo_watch_parts("sub/.git/HEAD") == 0);
    // The main worktree sees its linked worktrees come and go and switch branches; their indexes don't matter.
    CHECK(repo_watch_parts(".git/worktrees") == RP_WORKTREES);
    CHECK(repo_watch_parts(".git/worktrees/topic") == RP_WORKTREES);
    CHECK(repo_watch_parts(".git/worktrees/topic/HEAD") == (RP_BRANCHES | RP_WORKTREES));
    CHECK(repo_watch_parts(".git/worktrees/topic/locked") == RP_WORKTREES);
    CHECK(repo_watch_parts(".git/worktrees/topic/index") == 0);
    CHECK(repo_watch_parts(".git/worktrees/topic/logs/HEAD") == 0);
}

TEST(test_repo_watch_parts_git, "repo session: shared git dir paths of a linked worktree -> snapshot parts") {
    const u32 refs = RP_STATUS | RP_BRANCHES | RP_UNPUSHED;
    // Ours: under worktrees/topic/.
    CHECK(repo_watch_parts_git("worktrees/topic/HEAD", "topic") == (refs | RP_RECENT | RP_WORKTREES));
    CHECK(repo_watch_parts_git("worktrees\\Topic\\index", "topic") == RP_STATUS);
    CHECK(repo_watch_parts_git("worktrees/topic/FETCH_HEAD", "topic") == RP_FILES);
    CHECK(repo_watch_parts_git("worktrees/topic/MERGE_HEAD", "topic") == (RP_FILES | RP_STATUS));
    CHECK(repo_watch_parts_git("worktrees/topic/rebase-merge/done", "topic") == (RP_FILES | RP_STATUS));
    CHECK(repo_watch_parts_git("worktrees/topic/index.lock", "topic") == 0);
    CHECK(repo_watch_parts_git("worktrees/topic/commondir", "topic") == 0);
    CHECK(repo_watch_parts_git("worktrees/topic", "topic") == 0);
    // Shared.
    CHECK(repo_watch_parts_git("refs/heads/main", "topic") == refs);
    CHECK(repo_watch_parts_git("packed-refs", "topic") == (refs | RP_TAGS));
    CHECK(repo_watch_parts_git("config", "topic") == (refs | RP_REMOTES | RP_IDENTITY));
    CHECK(repo_watch_parts_git("refs/stash", "topic") == RP_STASH);
    CHECK(repo_watch_parts_git("info/exclude", "topic") == RP_STATUS);
    CHECK(repo_watch_parts_git("objects/ab/cdef", "topic") == 0);
    // The main worktree's own files: only its HEAD (a branch checked out there) matters to us.
    CHECK(repo_watch_parts_git("HEAD", "topic") == (RP_BRANCHES | RP_WORKTREES));
    CHECK(repo_watch_parts_git("index", "topic") == 0);
    CHECK(repo_watch_parts_git("FETCH_HEAD", "topic") == 0);
    CHECK(repo_watch_parts_git("MERGE_HEAD", "topic") == 0);
    CHECK(repo_watch_parts_git("rebase-merge/done", "topic") == 0);
    CHECK(repo_watch_parts_git("logs/HEAD", "topic") == 0);
    // Other linked worktrees.
    CHECK(repo_watch_parts_git("worktrees/other", "topic") == RP_WORKTREES);
    CHECK(repo_watch_parts_git("worktrees/other/HEAD", "topic") == (RP_BRANCHES | RP_WORKTREES));
    CHECK(repo_watch_parts_git("worktrees/other/gitdir", "topic") == RP_WORKTREES);
    CHECK(repo_watch_parts_git("worktrees/other/index", "topic") == 0);
    CHECK(repo_watch_parts_git("worktrees/topical/HEAD", "topic") == (RP_BRANCHES | RP_WORKTREES));
    CHECK(repo_watch_parts_git("worktreesx/HEAD", "topic") == 0);
    // A separate git dir of the main worktree (own = ""): its top-level files are ours.
    CHECK(repo_watch_parts_git("index", "") == RP_STATUS);
    CHECK(repo_watch_parts_git("FETCH_HEAD", nullptr) == RP_FILES);
    CHECK(repo_watch_parts_git("", "topic") == 0);
    CHECK(repo_watch_parts_git(nullptr, "topic") == 0);
}

TEST(test_repo_worktree_own, "repo session: this worktree's folder in the shared git dir") {
    char own[64];
    CHECK(repo_worktree_own("C:/r/.git/worktrees/topic", "C:/r/.git", own, sizeof(own)) && !strcmp(own, "topic"));
    CHECK(repo_worktree_own("c:\\R\\.git\\worktrees\\topic\\", "C:/r/.git/", own, sizeof(own)) && !strcmp(own, "topic"));
    CHECK(repo_worktree_own("C:/r/.git", "C:/r/.git", own, sizeof(own)) && !own[0]);
    CHECK(repo_worktree_own("C:/r/.git/worktrees", "C:/r/.git", own, sizeof(own)) && !own[0]);
    CHECK(repo_worktree_own("C:/r/.git/worktrees/a/b", "C:/r/.git", own, sizeof(own)) && !own[0]);
    CHECK(repo_worktree_own("C:/other/.git/worktrees/a", "C:/r/.git", own, sizeof(own)) && !own[0]);
    CHECK(repo_worktree_own("C:/r/.gitx/worktrees/a", "C:/r/.git", own, sizeof(own)) && !own[0]);
    CHECK(repo_worktree_own("C:/r/.git/worktrees/a", "", own, sizeof(own)) && !own[0]);
    char tiny[4];
    CHECK(!repo_worktree_own("C:/r/.git/worktrees/long-name", "C:/r/.git", tiny, sizeof(tiny)));
    CHECK(repo_path_under("C:/r/.git", "C:/r"));
    CHECK(repo_path_under("C:\\R", "c:/r/"));
    CHECK(!repo_path_under("C:/rx/.git", "C:/r"));
    CHECK(!repo_path_under("C:/", "C:/r"));
    CHECK(!repo_path_under("C:/r", ""));
}

TEST(test_repo_gate_parts, "repo session: pending refreshes collect their parts") {
    RepoRefreshGate g = {};
    CHECK(repo_gate_request(&g, RP_STATUS));
    CHECK(!repo_gate_request(&g, RP_TAGS));
    CHECK(!repo_gate_request(&g, RP_FILES));
    u32 parts = 0;
    CHECK(repo_gate_done(&g, &parts) && parts == (RP_TAGS | RP_FILES));
    CHECK(!repo_gate_done(&g, &parts));
    CHECK(repo_gate_request(&g));
    CHECK(!repo_gate_request(&g));
    CHECK(repo_gate_done(&g, &parts) && parts == RP_ALL);
}

TEST(test_repo_ignore_set, "repo session: ignored paths drop watcher events") {
    GitStrList l = {};
    const char* items[] = { "build/", "Out/Debug/", "src/gen.obj", "deep/a/b/" };
    git_text_add(&l.text, "", 0);
    for (const char* it : items) vec_push(&l.items, git_text_add_str(&l.text, it));
    RepoIgnoreSet s = {};
    repo_ignore_build(&s, &l);
    CHECK(repo_ignore_has(&s, "build"));
    CHECK(repo_ignore_has(&s, "build/x.o"));
    CHECK(repo_ignore_has(&s, "BUILD\\sub\\x.o"));
    CHECK(repo_ignore_has(&s, "out/debug/app.exe"));
    CHECK(!repo_ignore_has(&s, "out/release/app.exe"));
    CHECK(!repo_ignore_has(&s, "out"));
    CHECK(repo_ignore_has(&s, "src/gen.obj"));
    CHECK(!repo_ignore_has(&s, "src/gen.obj.txt"));
    CHECK(!repo_ignore_has(&s, "src/gen.obj/x"));      // a file entry covers nothing below it
    CHECK(!repo_ignore_has(&s, "src"));
    CHECK(!repo_ignore_has(&s, "builder/x"));
    CHECK(repo_ignore_has(&s, "deep/a/b/c/d.txt") && !repo_ignore_has(&s, "deep/a/c.txt"));
    CHECK(!repo_ignore_has(nullptr, "build/x"));
    repo_ignore_free(&s);
    CHECK(!repo_ignore_has(&s, "build/x"));
    git_str_list_free(&l);
}
