#include "test.h"
#include "git/branch.h"
#include "git/git.h"
#include "git/progress.h"
#include "git/worktree.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void test_remove_tree(const char* path);   // tests/test_util.cpp

namespace {

const char k_sha1[] = "b05f05b89bac0d5b1d4684b4926c9f3ca71cafae";

// main + locked (reason) + detached prunable (reason) + locked without reason + unborn; sep between fields.
u32 wt_sample(char sep, char* buf, u32 cap) {
    const char* fields[] = {
        "worktree C:/r/main", "HEAD b05f05b89bac0d5b1d4684b4926c9f3ca71cafae", "branch refs/heads/main", "",
        "worktree C:/r/wt1", "HEAD b05f05b89bac0d5b1d4684b4926c9f3ca71cafae", "branch refs/heads/feat/x", "locked on usb", "",
        "worktree C:/r/wt3", "HEAD b05f05b89bac0d5b1d4684b4926c9f3ca71cafae", "detached",
        "prunable gitdir file points to non-existent location", "",
        "worktree C:/r/wt4", "HEAD b05f05b89bac0d5b1d4684b4926c9f3ca71cafae", "branch refs/heads/nb", "locked",
        "future-key some value", "",
        "worktree C:/r/unborn", "HEAD 0000000000000000000000000000000000000000", "branch refs/heads/orphan", "",
    };
    u32 n = 0;
    for (const char* f : fields) {
        const u32 l = (u32)strlen(f);
        if (n + l + 1 > cap) break;
        memcpy(buf + n, f, l);
        n += l;
        buf[n++] = sep;
    }
    return n;
}

void check_sample(const GitWtList* l) {
    CHECK(l->items.count == 5);
    if (l->items.count != 5) return;
    const GitWt* w = l->items.data;
    CHECK(w[0].is_main && !w[0].bare && !w[0].detached && !w[0].locked);
    CHECK(!strcmp(git_wt_str(l, w[0].path), "C:/r/main") && !strcmp(git_wt_str(l, w[0].branch), "main"));
    CHECK(!strcmp(git_wt_str(l, w[0].head), k_sha1));
    CHECK(!w[1].is_main && w[1].locked && !strcmp(git_wt_str(l, w[1].lock_reason), "on usb"));
    CHECK(!strcmp(git_wt_str(l, w[1].branch), "feat/x"));
    CHECK(w[2].detached && !w[2].branch && w[2].prunable && !w[2].locked);
    CHECK(!strcmp(git_wt_str(l, w[2].prune_reason), "gitdir file points to non-existent location"));
    CHECK(w[3].locked && !w[3].lock_reason && !strcmp(git_wt_str(l, w[3].branch), "nb"));
    CHECK(!w[4].head && !strcmp(git_wt_str(l, w[4].branch), "orphan"));
}

// Every string offset of every item is inside the text buffer and NUL-terminated there.
bool offsets_ok(const GitWtList* l) {
    for (u32 i = 0; i < l->items.count; ++i) {
        const GitWt& w = l->items.data[i];
        const u32 offs[] = { w.path, w.head, w.branch, w.lock_reason, w.prune_reason };
        for (u32 o : offs) {
            if (o && o >= l->text.count) return false;
            if (o && !memchr(l->text.data + o, 0, l->text.count - o)) return false;
        }
        if (!w.path) return false;
    }
    return true;
}

bool out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
            const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    got '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

void commit_file(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

const GitWt* find(const GitWtList* l, const char* path) {
    const i32 i = git_wt_find(l, path);
    return i >= 0 ? &l->items.data[i] : nullptr;
}

} // namespace

TEST(test_worktree_parse, "worktree: parse porcelain -z and line mode") {
    char buf[2048];
    GitWtList l;
    Err err = {};
    u32 n = wt_sample('\0', buf, sizeof(buf));
    CHECKF(git_wt_list_parse(buf, n, '\0', &l, &err), "%s", err.msg);
    check_sample(&l);
    git_wt_list_free(&l);
    n = wt_sample('\n', buf, sizeof(buf));
    CHECKF(git_wt_list_parse(buf, n, '\n', &l, &err), "%s", err.msg);
    check_sample(&l);
    git_wt_list_free(&l);
    // Missing final separator(s): the last record is kept.
    n = wt_sample('\0', buf, sizeof(buf));
    CHECK(git_wt_list_parse(buf, n - 1, '\0', &l, &err) && l.items.count == 5);
    git_wt_list_free(&l);
    CHECK(git_wt_list_parse(buf, n - 2, '\0', &l, &err) && l.items.count == 5);
    git_wt_list_free(&l);
    // CRLF line mode, bare main worktree.
    const char crlf[] = "worktree C:/r/b.git\r\nbare\r\n\r\nworktree C:/r/bw\r\nHEAD " "b05f05b89bac0d5b1d4684b4926c9f3ca71cafae\r\n"
                        "branch refs/heads/feat\r\n\r\n";
    CHECK(git_wt_list_parse(crlf, sizeof(crlf) - 1, '\n', &l, &err) && l.items.count == 2);
    if (l.items.count == 2) {
        CHECK(l.items.data[0].is_main && l.items.data[0].bare && !l.items.data[0].head && !l.items.data[0].branch);
        CHECK(!strcmp(git_wt_str(&l, l.items.data[0].path), "C:/r/b.git"));
        CHECK(!l.items.data[1].is_main && !strcmp(git_wt_str(&l, l.items.data[1].branch), "feat"));
    }
    git_wt_list_free(&l);
    // Line mode C quoting (git >= 2.36 quotes paths / reasons with special characters); -z values are verbatim.
    const char quoted[] = "worktree \"C:/r/a\\\"b\\tc\\303\\251\"\nlocked \"two\\nlines\"\n\n"
                          "worktree \"C:/bad\\q\"\n\n";
    CHECK(git_wt_list_parse(quoted, sizeof(quoted) - 1, '\n', &l, &err) && l.items.count == 2);
    if (l.items.count == 2) {
        CHECK(!strcmp(git_wt_str(&l, l.items.data[0].path), "C:/r/a\"b\tc\xC3\xA9"));
        CHECK(!strcmp(git_wt_str(&l, l.items.data[0].lock_reason), "two\nlines"));
        CHECK(!strcmp(git_wt_str(&l, l.items.data[1].path), "\"C:/bad\\q\""));      // not valid quoting: verbatim
    }
    git_wt_list_free(&l);
    const char zq[] = "worktree \"C:/q\"\0locked a\nb\0\0";
    CHECK(git_wt_list_parse(zq, sizeof(zq) - 1, '\0', &l, &err) && l.items.count == 1);
    if (l.items.count == 1) {
        CHECK(!strcmp(git_wt_str(&l, l.items.data[0].path), "\"C:/q\""));
        CHECK(!strcmp(git_wt_str(&l, l.items.data[0].lock_reason), "a\nb"));
    }
    git_wt_list_free(&l);
}

TEST(test_worktree_parse_bad, "worktree: parse truncated / garbage / empty input") {
    char buf[2048];
    GitWtList l;
    Err err = {};
    // Empty input / separators only: an empty list.
    CHECK(git_wt_list_parse(nullptr, 0, '\0', &l, &err) && l.items.count == 0);
    git_wt_list_free(&l);
    CHECK(git_wt_list_parse("\0\0\0", 3, '\0', &l, &err) && l.items.count == 0);
    git_wt_list_free(&l);
    CHECK(git_wt_list_parse("\n\n", 2, '\n', &l, &err) && l.items.count == 0);
    git_wt_list_free(&l);
    // Garbage only: false with a message.
    err = {};
    CHECK(!git_wt_list_parse("foo\0bar\0\0", 9, '\0', &l, &err) && l.items.count == 0 && err.msg[0]);
    git_wt_list_free(&l);
    CHECK(!git_wt_list_parse("worktree\nHEAD x\n\n", 17, '\n', &l, &err));     // empty path
    git_wt_list_free(&l);
    // A garbage first record is skipped; the next one is not taken for the main worktree.
    const char g1[] = "HEAD abc\0branch refs/heads/x\0\0worktree C:/r/b\0HEAD nothex\0detached\0\0";
    CHECK(git_wt_list_parse(g1, sizeof(g1) - 1, '\0', &l, &err) && l.items.count == 1);
    if (l.items.count == 1) CHECK(!l.items.data[0].is_main && l.items.data[0].detached && !l.items.data[0].head);
    git_wt_list_free(&l);
    // Cut at every byte (both modes): never out of bounds, never more records than the full sample.
    const char seps[] = { '\0', '\n' };
    for (char sep : seps) {
        const u32 n = wt_sample(sep, buf, sizeof(buf));
        for (u32 cut = 0; cut <= n; ++cut) {
            char* copy = (char*)malloc(cut ? cut : 1);     // exact size: reads past `cut` hit the heap guard in debug
            memcpy(copy, buf, cut);
            const bool ok = git_wt_list_parse(copy, cut, sep, &l, &err);
            CHECKF(ok || cut < 10, "cut %u: %s", cut, err.msg);
            CHECK(l.items.count <= 5 && offsets_ok(&l));
            git_wt_list_free(&l);
            free(copy);
        }
    }
    // Pseudo-random bytes drawn from the sample's alphabet and separators.
    u32 seed = 12345;
    const char alpha[] = "worktree HEAD branch refs/heads/ locked prunable bare detached \"\\0123abc\r";
    for (u32 round = 0; round < 2000; ++round) {
        const u32 len = round % 200;
        for (u32 i = 0; i < len; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const u32 r = seed >> 8;
            buf[i] = r % 7 == 0 ? (round & 1 ? '\n' : '\0') : alpha[r % (sizeof(alpha) - 1)];
        }
        git_wt_list_parse(buf, len, round & 1 ? '\n' : '\0', &l, &err);
        CHECK(offsets_ok(&l));
        git_wt_list_free(&l);
    }
}

TEST(test_worktree_path_same, "worktree: path comparison") {
    CHECK(git_wt_path_same("C:/Users/a/repo", "c:\\users\\A\\Repo\\"));
    CHECK(git_wt_path_same("C:/Users/a/repo/", "C:/Users/a/repo"));
    CHECK(git_wt_path_same("C:/x/\xC3\xA9t\xC3\xA9", "C:\\X\\\xC3\x89T\xC3\x89"));      // été / ÉTÉ
    CHECK(!git_wt_path_same("C:/Users/a/repo", "C:/Users/a/repo2"));
    CHECK(!git_wt_path_same("C:/Users/a/rep", "C:/Users/a/repo"));
    CHECK(!git_wt_path_same(nullptr, "C:/a") && !git_wt_path_same("C:/a", nullptr));
    CHECK(git_wt_path_same("", "") && !git_wt_path_same("", "C:/a"));
    GitWtList l;
    Err err = {};
    char buf[2048];
    const u32 n = wt_sample('\0', buf, sizeof(buf));
    CHECK(git_wt_list_parse(buf, n, '\0', &l, &err));
    CHECK(git_wt_find(&l, "c:\\r\\WT3\\") == 2 && git_wt_find(&l, "C:/r/main") == 0 && git_wt_find(&l, "C:/r") == -1);
    git_wt_list_free(&l);
}

TEST(test_worktree_classify, "worktree: failure classification (in-worktree, local changes)") {
    struct Case {
        const char* text;
        u8 kind;
    };
    const Case cases[] = {
        { "fatal: 'feat' is already used by worktree at 'C:/r/wt1'\n", GF_IN_WORKTREE },
        { "fatal: 'feat' is already checked out at 'C:/r/wt1'\n", GF_IN_WORKTREE },
        { "error: cannot delete branch 'feat' used by worktree at 'C:/r/wt1'\n", GF_IN_WORKTREE },
        { "error: Cannot delete branch 'feat' checked out at 'C:/r/wt1'\n", GF_IN_WORKTREE },
        { "fatal: 'C:/r/wt3' contains modified or untracked files, use --force to delete it\n", GF_LOCAL_CHANGES },
        { "fatal: 'C:/r/x' already exists\n", GF_EXISTS },
    };
    for (const Case& c : cases) {
        ProcResult r = {};
        r.started = true;
        r.exit_code = 128;
        const u32 len = (u32)strlen(c.text);
        vec_reserve(&r.err, len + 1);
        memcpy(r.err.data, c.text, len + 1);
        r.err.count = len;
        const u8 k = git_fail_classify(&r);
        CHECKF(k == c.kind, "%s -> %s", c.text, git_fail_name(k));
        proc_result_free(&r);
    }
    CHECK(!strcmp(git_fail_name(GF_IN_WORKTREE), "in-worktree"));
}

TEST(test_worktree_repo, "worktree: add / list / in-worktree failures / remove / lock / move / prune") {
    char dir[1024], links[1024], p_feat[1100], p_nb[1100], p_det[1100], p_x[1100], p_moved[1100], p_ne[1100];
    test_repo("wtr", true, dir, sizeof(dir));
    test_git(dir, "branch", "feat", nullptr);
    test_git(dir, "branch", "other", nullptr);
    Vec<char> first = {};
    test_git_out(dir, &first, "rev-parse", "HEAD", nullptr);
    commit_file(dir, "b.txt", "b\n", "second");
    test_dir("wtr_links", links, sizeof(links));
    test_path(links, "feat", p_feat, sizeof(p_feat));
    test_path(links, "nb", p_nb, sizeof(p_nb));
    test_path(links, "det", p_det, sizeof(p_det));
    test_path(links, "x", p_x, sizeof(p_x));
    test_path(links, "moved", p_moved, sizeof(p_moved));
    test_path(links, "ne", p_ne, sizeof(p_ne));
    GitOpResult res;
    Err err = {};

    GitWtAddOpts o = {};
    o.path = p_feat;
    o.kind = GWA_BRANCH;
    o.branch = "feat";
    CHECKF(git_wt_add(dir, &o, &res, &err), "add feat: %s", err.msg);
    o = {};
    o.path = p_nb;
    o.kind = GWA_NEW_BRANCH;
    o.branch = "nb";
    o.start = "HEAD~1";
    CHECKF(git_wt_add(dir, &o, &res, &err), "add nb: %s", err.msg);
    o = {};
    o.path = p_det;
    o.kind = GWA_DETACH;
    o.start = "HEAD~1";
    CHECKF(git_wt_add(dir, &o, &res, &err), "add detached: %s", err.msg);
    CHECK(out_is(p_nb, "nb", "branch", "--show-current"));
    CHECK(out_is(p_det, "", "branch", "--show-current"));

    GitWtList l;
    CHECKF(git_wt_list(dir, &l, &err), "list: %s", err.msg);
    CHECK(l.items.count == 4);
    CHECK(git_wt_find(&l, dir) == 0 && l.items.count && l.items.data[0].is_main);
    if (l.items.count) CHECK(!strcmp(git_wt_str(&l, l.items.data[0].branch), "main"));
    const GitWt* w = find(&l, p_feat);
    CHECK(w && !w->is_main && !strcmp(git_wt_str(&l, w->branch), "feat") && !strcmp(git_wt_str(&l, w->head), first.data));
    w = find(&l, p_nb);
    CHECK(w && !strcmp(git_wt_str(&l, w->branch), "nb") && !strcmp(git_wt_str(&l, w->head), first.data));
    w = find(&l, p_det);
    CHECK(w && w->detached && !w->branch && !strcmp(git_wt_str(&l, w->head), first.data));
    // The line-mode parser reads git's line output the same way.
    Vec<char> lines = {};
    GitWtList l2;
    CHECK(test_git_out(dir, &lines, "worktree", "list", "--porcelain", nullptr));
    CHECK(git_wt_list_parse(lines.data, lines.count, '\n', &l2, &err) && l2.items.count == l.items.count);
    for (u32 i = 0; i < l.items.count && i < l2.items.count; ++i)
        CHECK(!strcmp(git_wt_str(&l, l.items.data[i].path), git_wt_str(&l2, l2.items.data[i].path)) &&
              !strcmp(git_wt_str(&l, l.items.data[i].branch), git_wt_str(&l2, l2.items.data[i].branch)));
    git_wt_list_free(&l2);
    vec_free(&lines);
    git_wt_list_free(&l);

    // A branch checked out elsewhere: worktree add, branch delete, switch.
    o = {};
    o.path = p_x;
    o.kind = GWA_BRANCH;
    o.branch = "feat";
    CHECK(!git_wt_add(dir, &o, &res, &err));
    CHECKF(res.fail == GF_IN_WORKTREE, "add feat again: %s: %s", git_fail_name(res.fail), err.msg);
    o.branch = "main";
    CHECK(!git_wt_add(dir, &o, &res, &err) && res.fail == GF_IN_WORKTREE);
    o.branch = "nosuch";
    CHECK(!git_wt_add(dir, &o, &res, &err) && res.fail == GF_ERROR && strstr(err.msg, "no local branch"));
    test_git(dir, "tag", "v1", nullptr);
    o.branch = "v1";        // a tag, not a branch: refused instead of a detached worktree
    CHECK(!git_wt_add(dir, &o, &res, &err) && res.fail == GF_ERROR && !test_exists(links, "x"));
    o.kind = GWA_NEW_BRANCH;
    o.branch = "other";
    CHECK(!git_wt_add(dir, &o, &res, &err));
    CHECKF(res.fail == GF_EXISTS, "new branch exists: %s: %s", git_fail_name(res.fail), err.msg);
    test_write(p_ne, "f.txt", "x\n");
    o = {};
    o.path = p_ne;
    o.kind = GWA_DETACH;
    CHECK(!git_wt_add(dir, &o, &res, &err));
    CHECKF(res.fail == GF_EXISTS, "non-empty folder: %s: %s", git_fail_name(res.fail), err.msg);
    o.path = "";
    CHECK(!git_wt_add(dir, &o, &res, &err));
    o.path = p_x;
    o.start = "--orphan";
    CHECK(!git_wt_add(dir, &o, &res, &err));
    CHECK(!git_branch_delete(dir, "feat", false, &res, &err));
    CHECKF(res.fail == GF_IN_WORKTREE, "branch -d: %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(!git_branch_delete(dir, "feat", true, &res, &err) && res.fail == GF_IN_WORKTREE);
    GitSwitchOpts so = {};
    so.target = "feat";
    so.kind = GSW_BRANCH;
    so.dirty = GDM_REFUSE;
    CHECK(!git_switch(dir, &so, &res, &err));
    CHECKF(res.fail == GF_IN_WORKTREE, "switch: %s: %s", git_fail_name(res.fail), err.msg);
    CHECK(out_is(dir, "main", "branch", "--show-current"));

    // Remove with changes: refused, then forced.
    test_write(p_det, "untracked.txt", "u\n");
    CHECK(!git_wt_remove(dir, p_det, false, &res, &err));
    CHECKF(res.fail == GF_LOCAL_CHANGES, "remove untracked: %s: %s", git_fail_name(res.fail), err.msg);
    test_write(p_nb, "README.md", "changed\n");
    CHECK(!git_wt_remove(dir, p_nb, false, &res, &err) && res.fail == GF_LOCAL_CHANGES);
    CHECKF(git_wt_remove(dir, p_det, true, &res, &err), "remove --force: %s", err.msg);
    CHECK(!test_exists(links, "det"));

    // Lock / unlock.
    CHECKF(git_wt_lock(dir, p_feat, "on usb", &res, &err), "lock: %s", err.msg);
    CHECK(git_wt_lock(dir, p_nb, nullptr, &res, &err));
    CHECK(git_wt_list(dir, &l, &err));
    w = find(&l, p_feat);
    CHECK(w && w->locked && !strcmp(git_wt_str(&l, w->lock_reason), "on usb"));
    w = find(&l, p_nb);
    CHECK(w && w->locked && !w->lock_reason);
    git_wt_list_free(&l);
    CHECK(!git_wt_lock(dir, p_feat, "again", &res, &err) && res.fail == GF_ERROR);
    CHECK(!git_wt_remove(dir, p_feat, false, &res, &err) && strstr(err.msg, "locked"));
    CHECK(!git_wt_remove(dir, p_feat, true, &res, &err) && test_exists(links, "feat"));
    CHECK(!git_wt_move(dir, p_nb, p_moved, &res, &err));
    CHECKF(git_wt_unlock(dir, p_nb, &res, &err), "unlock: %s", err.msg);
    CHECK(!git_wt_unlock(dir, p_nb, &res, &err) && res.fail == GF_ERROR);
    CHECK(!git_wt_lock(dir, p_nb, "bad\nreason", &res, &err));

    // Move.
    CHECKF(git_wt_move(dir, p_nb, p_moved, &res, &err), "move: %s", err.msg);
    CHECK(git_wt_list(dir, &l, &err));
    CHECK(git_wt_find(&l, p_nb) < 0 && git_wt_find(&l, p_moved) > 0);
    git_wt_list_free(&l);
    CHECK(!git_wt_move(dir, dir, p_x, &res, &err));     // the main worktree

    // Prune a worktree whose folder is gone.
    CHECK(git_wt_unlock(dir, p_feat, &res, &err));
    test_remove_tree(p_feat);
    CHECK(git_wt_list(dir, &l, &err));
    w = find(&l, p_feat);
    CHECK(w && w->prunable && w->prune_reason);
    git_wt_list_free(&l);
    CHECKF(git_wt_prune(dir, &res, &err), "prune: %s", err.msg);
    CHECK(git_wt_list(dir, &l, &err));
    CHECK(git_wt_find(&l, p_feat) < 0 && l.items.count == 2);
    git_wt_list_free(&l);
    CHECK(git_branch_delete(dir, "feat", false, &res, &err));     // no longer checked out anywhere
    vec_free(&first);
}

TEST(test_worktree_unborn_bare, "worktree: list of an unborn and a bare repository") {
    char dir[1024], bare[1024];
    test_repo("wtu", false, dir, sizeof(dir));
    GitWtList l;
    Err err = {};
    CHECKF(git_wt_list(dir, &l, &err), "%s", err.msg);
    CHECK(l.items.count == 1 && l.items.data[0].is_main && !l.items.data[0].head);
    if (l.items.count) CHECK(!strcmp(git_wt_str(&l, l.items.data[0].branch), "main"));
    git_wt_list_free(&l);
    test_bare_repo("wtu_bare", bare, sizeof(bare));
    CHECKF(git_wt_list(bare, &l, &err), "%s", err.msg);
    CHECK(l.items.count == 1 && l.items.data[0].bare && l.items.data[0].is_main && git_wt_find(&l, bare) == 0);
    git_wt_list_free(&l);
}
