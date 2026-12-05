// End-to-end: linked worktrees through the real GUI (e2e.h): the worktrees section, opening the worktree that has a
// branch checked out from its branch row, creating and removing a worktree with the dialogs, and the watcher on the
// shared git dir (a branch made in the main worktree shows up in the linked one).
#include "e2e.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

TEST(test_e2e_worktree_open, "e2e: worktrees - listed, opened from a branch row and from the section") {
    if (!e2e_gui_available("e2e worktree open")) return;
    char repo[1024], wt[1100];
    e2e_repo("e2e-wt", true, repo, sizeof(repo));
    snprintf(wt, sizeof(wt), "%s-topic", repo);
    test_git(repo, "worktree", "add", "-q", "-b", "topic", wt, nullptr);
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "expect:worktrees=2\n"
            "act:nav.activate:branches/topic\n"         // checked out in the other worktree: opens that one
            "wait:idle\n"
            "until:branch=topic\n"
            "expect:repo~e2e-wt-topic\n"
            "act:nav.activate:worktrees/#0\n"           // the main worktree, from the section
            "wait:idle\n"
            "until:branch=main\n"
            "expect:repo!~-topic",
            &r);
    e2e_free(&r);
}

TEST(test_e2e_worktree_dialogs, "e2e: worktrees - new worktree dialog, remove with changes asks again") {
    if (!e2e_gui_available("e2e worktree dialogs")) return;
    char repo[1024], wt[1100], script[4000];
    e2e_repo("e2e-wtd", true, repo, sizeof(repo));
    snprintf(wt, sizeof(wt), "%s-spike", repo);
    // Run 1: a new branch "spike" in the default folder next to the repository, not opened. Run 2 (after an untracked
    // file was put into it): removed, which asks again before forcing.
    E2eRun r;
    e2e_run(repo,
            "wait:idle\n"
            "open:worktree-new\n"
            "type:spike\n"
            "click:Open the worktree when it is created\n"
            "click:Create worktree\n"
            "wait:idle\n"
            "until:worktrees=2\n"
            "expect:branch=main",
            &r);
    e2e_free(&r);
    Vec<char> out = {};
    CHECK(!strcmp(e2e_git(wt, &out, "branch", "--show-current"), "spike"));
    vec_free(&out);
    test_write(wt, "scratch.txt", "x\n");
    snprintf(script, sizeof(script),
             "wait:idle\n"
             "expect:worktrees=2\n"
             "open:worktree-remove:%s\n"
             "click:Remove\n"
             "wait:idle\n"
             "click:Remove anyway\n"
             "wait:idle\n"
             "until:worktrees=1",
             wt);
    e2e_run(repo, script, &r);
    e2e_free(&r);
    CHECK(!test_exists(wt, "scratch.txt"));
}

namespace {
struct LaterBranch {
    const char* repo;
    char marker[1100];          // the script's state dump once the GUI is idle on the linked worktree
};
}  // namespace

static DWORD WINAPI later_branch(void* p) {
    LaterBranch* lb = (LaterBranch*)p;
    wchar_t w[1100];
    MultiByteToWideChar(CP_UTF8, 0, lb->marker, -1, w, (int)ARRAY_COUNT(w));
    for (u32 i = 0; i < 600 && GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES; ++i) Sleep(100);
    test_git(lb->repo, "branch", "later", nullptr);
    return 0;
}

TEST(test_e2e_worktree_watch, "e2e: worktrees - the linked worktree sees refs change in the shared git dir") {
    if (!e2e_gui_available("e2e worktree watch")) return;
    char repo[1024], wt[1100];
    e2e_repo("e2e-wtw", true, repo, sizeof(repo));
    snprintf(wt, sizeof(wt), "%s-topic", repo);
    test_git(repo, "worktree", "add", "-q", "-b", "topic", wt, nullptr);
    // The new branch is written to <repo>\.git\refs\heads: outside the linked worktree's folder, so only the watcher
    // on the shared git dir can notice it (scripted runs get no activation refresh).
    LaterBranch lb = { repo, {} };
    char dir[1024], script[1400];
    test_path(test_dir("e2e-wtw-marker", dir, sizeof(dir)), "idle.json", lb.marker, sizeof(lb.marker));
    snprintf(script, sizeof(script),
             "wait:idle\n"
             "expect:branches=2\n"
             "state:%s\n"
             "until:branches=3",
             lb.marker);
    HANDLE th = CreateThread(nullptr, 0, later_branch, &lb, 0, nullptr);
    CHECK(th != nullptr);
    E2eRun r;
    e2e_run(wt, script, &r);
    if (th) {
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
    }
    e2e_free(&r);
}
