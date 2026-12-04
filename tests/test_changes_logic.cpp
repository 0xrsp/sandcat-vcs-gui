// Changes / conflicts logic (src/app/changes_logic.*, conflicts_logic.*) on temp repositories.
#include "test.h"
#include "app/changes_logic.h"
#include "app/conflicts_logic.h"
#include "git/config.h"
#include "git/git.h"
#include "git/refs.h"
#include "git/repo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

bool out_is(const char* dir, const char* want, const char* a, const char* b = nullptr, const char* c = nullptr,
            const char* d = nullptr) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, a, b, c, d, nullptr) && o.data && strcmp(o.data, want) == 0;
    if (!ok) fprintf(stderr, "    git %s %s: got '%s', want '%s'\n", a, b ? b : "", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

bool file_is(const char* dir, const char* rel, const char* want) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && strcmp(v.data, want) == 0;
    if (!ok) fprintf(stderr, "    %s = '%s', want '%s'\n", rel, v.data ? v.data : "(missing)", want);
    vec_free(&v);
    return ok;
}

void commit_file(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

// Status -> store sync, like a snapshot refresh.
void sync(const char* dir, ChgSet* set) {
    GitStatus st = {};
    Err err = {};
    CHECKF(git_status(dir, nullptr, &st, &err), "status: %s", err.msg);
    chg_sync(set, &st);
    git_status_free(&st);
}

DiffFile* load(const char* dir, const char* path, bool untracked = false) {
    DiffFile* f = (DiffFile*)calloc(1, sizeof(DiffFile));
    DiffOpts o = {};
    o.context = -1;
    Err err = {};
    const bool ok = untracked ? git_diff_untracked(dir, path, &o, f, &err) : git_diff_worktree(dir, path, nullptr, &o, f, &err);
    CHECKF(ok, "diff %s: %s", path, err.msg);
    return f;
}

// Index of the first change line of `kind` whose text is `text`.
u32 line_of(const DiffFile* f, u8 kind, const char* text) {
    for (u32 i = 0; i < f->lines.count; ++i) {
        const DiffLine& l = f->lines.data[i];
        if (l.kind == kind && l.len == strlen(text) && !memcmp(diff_str(f, l.text), text, l.len)) return i;
    }
    CHECKF(false, "line %s not found", text);
    return 0;
}

bool commit(const ChgSet* set, const char* dir, const char* summary, const char* desc, const char* co, bool amend,
            ChgCommitResult* res, Err* err) {
    ChgCommitReq* r = chg_commit_req(set, dir, summary, desc, co, amend);
    const bool ok = chg_commit_run(r, res, err);
    chg_commit_req_free(r);
    return ok;
}

}  // namespace

TEST(test_chg_selection_refresh, "changes: selection kept by path across refreshes, remapped when the diff changes") {
    char dir[1024];
    test_repo("chg_sel", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n", "base");
    test_write(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\n9\nTEN\n");
    test_write(dir, "n.txt", "new\n");
    ChgSet set = {};
    sync(dir, &set);
    CHECK(set.files.count == 2);
    const i32 a = chg_find(&set, "a.txt"), n = chg_find(&set, "n.txt");
    CHECK(a >= 0 && n >= 0);
    CHECK(set.files.data[n].status == DFS_UNTRACKED && set.files.data[a].status == DFS_MODIFIED);
    CHECK(chg_check(&set, (u32)a) == 1 && chg_header_check(&set) == 1);

    // Deselect "+TEN" (and its "-10"): partial.
    chg_adopt_diff(&set, (u32)a, load(dir, "a.txt"));
    const DiffFile* d = set.files.data[a].diff;
    CHECK(d && diff_sel_count(&set.files.data[a].sel, d) == 4);
    chg_set_line(&set, (u32)a, line_of(d, DL_ADD, "TEN"), false);
    chg_set_line(&set, (u32)a, line_of(d, DL_DEL, "10"), false);
    CHECK(set.files.data[a].state == DSS_PARTIAL && chg_check(&set, (u32)a) == 2 && chg_header_check(&set) == 2);
    chg_toggle(&set, (u32)n);
    CHECK(set.files.data[n].state == DSS_NONE);

    // Refresh with the same content: state, selection and the diff object survive; an identical reload keeps it.
    const DiffFile* before = set.files.data[a].diff;
    sync(dir, &set);
    const i32 a2 = chg_find(&set, "a.txt");
    CHECK(a2 >= 0 && set.files.data[a2].diff == before && set.files.data[a2].state == DSS_PARTIAL);
    CHECK(set.files.data[chg_find(&set, "n.txt")].state == DSS_NONE);
    CHECK(!chg_adopt_diff(&set, (u32)a2, load(dir, "a.txt")));
    CHECK(set.files.data[a2].diff == before);

    // The file changes above the selection: line indices move, the choices follow the lines.
    test_write(dir, "a.txt", "0\n1\nTWO\n3\n4\n5\n6\n7\n8\n9\nTEN\n");
    sync(dir, &set);
    const i32 a3 = chg_find(&set, "a.txt");
    CHECK(chg_adopt_diff(&set, (u32)a3, load(dir, "a.txt")));
    d = set.files.data[a3].diff;
    const DiffSelection* s = &set.files.data[a3].sel;
    CHECK(!diff_sel_get(s, line_of(d, DL_ADD, "TEN")) && !diff_sel_get(s, line_of(d, DL_DEL, "10")));
    CHECK(diff_sel_get(s, line_of(d, DL_ADD, "TWO")) && diff_sel_get(s, line_of(d, DL_DEL, "2")));
    CHECK(diff_sel_get(s, line_of(d, DL_ADD, "0")));        // new line: majority of the old selection was on
    CHECK(set.files.data[a3].state == DSS_PARTIAL);

    // A file that disappears is dropped; a new one comes in included; select all / none.
    test_git(dir, "checkout", "--", "a.txt", nullptr);
    test_write(dir, "m.txt", "m\n");
    sync(dir, &set);
    CHECK(chg_find(&set, "a.txt") < 0 && set.files.count == 2);
    CHECK(set.files.data[chg_find(&set, "m.txt")].state == DSS_ALL);
    chg_set_all(&set, false);
    CHECK(chg_header_check(&set) == 0 && chg_included_count(&set) == 0);
    chg_set_all(&set, true);
    CHECK(chg_header_check(&set) == 1 && chg_included_count(&set) == 2);
    chg_free(&set);
}

TEST(test_chg_remap_pure, "changes: remap keeps unchanged lines, new lines follow the majority") {
    const char* old_diff = "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,3 +1,3 @@\n a\n-b\n+B\n c\n@@ -10,1 +10,3 @@\n j\n+k1\n+k2\n";
    const char* new_diff = "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,3 +1,4 @@\n a\n-b\n+B\n+B2\n c\n@@ -10,1 +11,3 @@\n j\n+k1\n+k2\n";
    DiffFile of = {}, nf = {};
    Err err = {};
    CHECK(diff_parse(old_diff, strlen(old_diff), nullptr, &of, &err));
    CHECK(diff_parse(new_diff, strlen(new_diff), nullptr, &nf, &err));
    DiffSelection os = {}, ns = {};
    diff_sel_init(&os, &of, true);
    diff_sel_set(&os, &of, line_of(&of, DL_ADD, "k2"), false);
    chg_remap(&of, &os, &nf, &ns);
    CHECK(diff_sel_get(&ns, line_of(&nf, DL_DEL, "b")) && diff_sel_get(&ns, line_of(&nf, DL_ADD, "B")));
    CHECK(diff_sel_get(&ns, line_of(&nf, DL_ADD, "k1")) && !diff_sel_get(&ns, line_of(&nf, DL_ADD, "k2")));
    CHECK(diff_sel_get(&ns, line_of(&nf, DL_ADD, "B2")));      // 3 of 4 were selected
    diff_sel_set_all(&os, &of, false);
    diff_sel_set(&os, &of, line_of(&of, DL_ADD, "k1"), true);
    chg_remap(&of, &os, &nf, &ns);
    CHECK(!diff_sel_get(&ns, line_of(&nf, DL_ADD, "B2")) && diff_sel_get(&ns, line_of(&nf, DL_ADD, "k1")));
    CHECK(chg_diff_hash(&of) != chg_diff_hash(&nf));
    diff_sel_free(&os);
    diff_sel_free(&ns);
    diff_file_free(&of);
    diff_file_free(&nf);
}

TEST(test_chg_commit_partial, "changes: commit of a partial selection end to end, stale selections refused") {
    char dir[1024];
    test_repo("chg_commit", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n", "base");
    test_write(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\n9\nTEN\n");
    test_write(dir, "b.txt", "b\n");
    test_write(dir, "skip.txt", "not this\n");
    test_write(dir, "n.txt", "n1\nn2\n");
    ChgSet set = {};
    sync(dir, &set);
    const u32 a = (u32)chg_find(&set, "a.txt"), nn = (u32)chg_find(&set, "n.txt");
    chg_adopt_diff(&set, a, load(dir, "a.txt"));
    chg_set_line(&set, a, line_of(set.files.data[a].diff, DL_ADD, "TEN"), false);
    chg_set_line(&set, a, line_of(set.files.data[a].diff, DL_DEL, "10"), false);
    chg_adopt_diff(&set, nn, load(dir, "n.txt", true));
    chg_set_line(&set, nn, line_of(set.files.data[nn].diff, DL_ADD, "n2"), false);
    chg_set_included(&set, (u32)chg_find(&set, "skip.txt"), false);
    CHECK(chg_included_count(&set) == 3);

    ChgCommitResult res;
    Err err = {};
    CHECKF(commit(&set, dir, "  Partial  ", "\nbody line\n\n", "Ann <ann@example.com>\nnot valid\n", false, &res, &err), "%s", err.msg);
    CHECK(strlen(res.sha) >= 40 && !res.stale);
    CHECK(out_is(dir, "1\nTWO\n3\n4\n5\n6\n7\n8\n9\n10", "show", "HEAD:a.txt"));
    CHECK(out_is(dir, "n1", "show", "HEAD:n.txt"));
    CHECK(out_is(dir, "b", "show", "HEAD:b.txt"));
    CHECK(out_is(dir, "Partial\n\nbody line\n\nCo-authored-by: Ann <ann@example.com>", "log", "-1", "--format=%B"));
    CHECK(file_is(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\n9\nTEN\n"));      // working tree untouched
    CHECK(out_is(dir, "?? skip.txt", "status", "--porcelain", "--", "skip.txt"));

    // Stale: the file changes after the lines were picked (no refresh in between) -> nothing committed.
    sync(dir, &set);
    const u32 a2 = (u32)chg_find(&set, "a.txt");
    chg_adopt_diff(&set, a2, load(dir, "a.txt"));
    chg_set_included(&set, a2, true);
    chg_set_line(&set, a2, line_of(set.files.data[a2].diff, DL_ADD, "TEN"), false);
    test_write(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\nNINE\nTEN\n");
    Vec<char> head = {};
    test_git_out(dir, &head, "rev-parse", "HEAD", nullptr);
    CHECK(!commit(&set, dir, "stale", "", "", false, &res, &err) && res.stale && !strcmp(res.stale_path, "a.txt"));
    CHECK(out_is(dir, head.data, "rev-parse", "HEAD"));
    vec_free(&head);

    // Amend: message replaced, content of the selection added.
    sync(dir, &set);
    chg_set_all(&set, false);
    chg_set_included(&set, (u32)chg_find(&set, "skip.txt"), true);
    CHECKF(commit(&set, dir, "Amended", "", "", true, &res, &err), "%s", err.msg);
    CHECK(out_is(dir, "Amended", "log", "-1", "--format=%B"));
    CHECK(out_is(dir, "not this", "show", "HEAD:skip.txt"));
    CHECK(out_is(dir, "3", "rev-list", "--count", "HEAD"));      // README, base, Partial (amended)
    chg_free(&set);

    char bad[64];
    CHECK(chg_coauthors_check("A <a@x.org>\n  B b <b@y>  \n", bad, sizeof(bad)) == 2 && !bad[0]);
    CHECK(chg_coauthors_check("A <a@x.org>\nnobody\n<x@y>\n", bad, sizeof(bad)) == 1 && !strcmp(bad, "nobody"));
}

TEST(test_chg_undo_identity, "changes: undo last commit puts the message back; identity set; message split") {
    char dir[1024];
    test_repo("chg_undo", true, dir, sizeof(dir));
    test_write(dir, "u.txt", "u\n");
    ChgSet set = {};
    sync(dir, &set);
    ChgCommitResult res;
    Err err = {};
    CHECKF(commit(&set, dir, "Undo me", "second\nthird", "", false, &res, &err), "%s", err.msg);
    Vec<char> msg = {};
    CHECKF(chg_head_message(dir, &msg, &err) && msg.data && !strncmp(msg.data, "Undo me\n\nsecond\nthird", 21), "[%s] %s",
           msg.data ? msg.data : "", err.msg);
    vec_free(&msg);
    GitCommitUndo u = {};
    CHECKF(chg_undo_run(dir, &u, &err), "%s", err.msg);
    char summary[128], desc[256];
    chg_message_split(u.message.data, summary, sizeof(summary), desc, sizeof(desc));
    CHECK(!strcmp(summary, "Undo me") && !strcmp(desc, "second\nthird"));
    git_commit_undo_free(&u);
    CHECK(out_is(dir, "A  u.txt", "status", "--porcelain"));
    chg_free(&set);

    CHECKF(chg_identity_set(dir, false, " Repo Person ", "rp@example.com", &err), "%s", err.msg);
    CHECK(out_is(dir, "Repo Person", "config", "--local", "user.name"));
    CHECK(out_is(dir, "rp@example.com", "config", "--local", "user.email"));
    CHECK(!chg_identity_set(dir, false, "", "x@y", &err));
}

TEST(test_chg_discard_ignore, "changes: discard files / selected lines, ignore file / extension") {
    char dir[1024];
    test_repo("chg_discard", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n", "base");
    commit_file(dir, "m.txt", "m\n", "m");
    test_write(dir, "a.txt", "1\nTWO\n3\n4\n5\n6\n7\n8\n9\nTEN\n");
    test_write(dir, "m.txt", "changed\n");
    test_write(dir, "u.tmp", "untracked\n");

    // Lines: discard only TWO (and -2).
    ChgSet set = {};
    sync(dir, &set);
    const u32 a = (u32)chg_find(&set, "a.txt");
    chg_adopt_diff(&set, a, load(dir, "a.txt"));
    const ChgFile& f = set.files.data[a];
    ChgDiscardLinesReq lr = {};
    snprintf(lr.repo, sizeof(lr.repo), "%s", dir);
    snprintf(lr.path, sizeof(lr.path), "a.txt");
    lr.hash = f.hash;
    lr.line_count = f.diff->lines.count;
    DiffSelection pick = {};
    diff_sel_init(&pick, f.diff, false);
    diff_sel_set(&pick, f.diff, line_of(f.diff, DL_ADD, "TWO"), true);
    diff_sel_set(&pick, f.diff, line_of(f.diff, DL_DEL, "2"), true);
    for (u32 i = 0; i < pick.bits.count; ++i) vec_push(&lr.bits, pick.bits.data[i]);
    bool stale = false;
    Err err = {};
    CHECKF(chg_discard_lines_run(&lr, &stale, &err), "%s", err.msg);
    CHECK(file_is(dir, "a.txt", "1\n2\n3\n4\n5\n6\n7\n8\n9\nTEN\n"));
    CHECK(!chg_discard_lines_run(&lr, &stale, &err) && stale);      // the same request again: the diff changed
    vec_free(&lr.bits);
    diff_sel_free(&pick);

    // Whole files: modified restored, untracked to the Recycle Bin.
    ChgDiscardReq* r = chg_discard_req(dir);
    chg_discard_add(r, "m.txt", nullptr, DFS_MODIFIED);
    CHECK(!chg_discard_recycles(r));
    chg_discard_add(r, "u.tmp", nullptr, DFS_UNTRACKED);
    CHECK(chg_discard_recycles(r));
    CHECKF(chg_discard_run(r, &err), "%s", err.msg);
    chg_discard_req_free(r);
    CHECK(file_is(dir, "m.txt", "m\n") && !test_exists(dir, "u.tmp"));

    // Permanent delete (no Recycle Bin on the volume, user agreed).
    test_write(dir, "gone.txt", "x\n");
    r = chg_discard_req(dir);
    r->permanent = true;
    chg_discard_add(r, "gone.txt", nullptr, DFS_UNTRACKED);
    CHECKF(chg_discard_run(r, &err), "%s", err.msg);
    chg_discard_req_free(r);
    CHECK(!test_exists(dir, "gone.txt"));
    r = chg_discard_req(dir);
    r->permanent = true;
    chg_discard_add(r, "../outside.txt", nullptr, DFS_UNTRACKED);
    CHECK(!chg_discard_run(r, &err));
    chg_discard_req_free(r);
    CHECK(chg_recycle_available(dir));          // %TEMP% is on a fixed drive here
    chg_free(&set);

    char pat[256];
    CHECK(chg_ignore_pattern("dir/x.log", false, pat, sizeof(pat)) && !strcmp(pat, "/dir/x.log"));
    CHECK(chg_ignore_pattern("dir/x.tar.gz", true, pat, sizeof(pat)) && !strcmp(pat, "*.gz"));
    CHECK(chg_ignore_pattern("a[1].t*x", true, pat, sizeof(pat)) && !strcmp(pat, "*.t\\*x"));
    CHECK(!chg_ignore_pattern(".env", true, pat, sizeof(pat)) && !chg_ignore_pattern("Makefile", true, pat, sizeof(pat)));
    test_write(dir, "logs/a.log", "a\n");
    test_write(dir, "b.log", "b\n");
    test_write(dir, "keep.txt", "k\n");
    const char* paths[] = { "keep.txt" };
    CHECKF(chg_ignore_run(dir, paths, 1, false, &err), "%s", err.msg);
    const char* logs[] = { "b.log" };
    CHECKF(chg_ignore_run(dir, logs, 1, true, &err), "%s", err.msg);
    CHECK(file_is(dir, ".gitignore", "/keep.txt\n*.log\n"));
    CHECK(out_is(dir, ".gitignore", "ls-files", "--others", "--exclude-standard"));
}

TEST(test_chg_stash, "changes: stash all as ours, replace, files + diffs, restore, discard") {
    char dir[1024];
    test_repo("chg_stash", true, dir, sizeof(dir));
    commit_file(dir, "a.txt", "a\n", "a");
    test_write(dir, "a.txt", "a changed\n");
    test_write(dir, "new.txt", "new\n");
    ChgStashReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", dir);
    snprintf(r.branch, sizeof(r.branch), "main");
    r.op = CHG_STASH_PUSH;
    r.index = -1;
    GitOpResult res;
    Err err = {};
    CHECKF(chg_stash_run(&r, &res, &err), "%s", err.msg);
    CHECK(res.outcome == GO_DONE);
    CHECK(out_is(dir, "", "status", "--porcelain"));
    GitStashList l = {};
    CHECK(git_stash_list(dir, &l, &err));
    i32 ours = git_stash_find_ours(&l, "main");
    CHECK(ours == 0);

    // Files + diffs of our stash.
    GitStashFiles sf = {};
    CHECKF(git_stash_files(dir, (u32)ours, &sf, &err), "%s", err.msg);
    CHECK(sf.files.count == 2);
    for (u32 i = 0; i < sf.files.count; ++i) {
        DiffFile d = {};
        CHECKF(chg_stash_file_diff(dir, &sf, i, nullptr, &d, &err), "%s", err.msg);
        CHECK(d.added == 1);
        diff_file_free(&d);
    }
    git_stash_files_free(&sf);

    // Stash again replacing ours: still one stash, with the new content.
    test_write(dir, "a.txt", "second\n");
    r.index = ours;
    snprintf(r.sha, sizeof(r.sha), "%s", git_stash_str(&l, l.entries.data[ours].sha));
    CHECKF(chg_stash_run(&r, &res, &err), "%s", err.msg);
    git_stash_list_free(&l);
    CHECK(git_stash_list(dir, &l, &err) && l.entries.count == 1);
    ours = git_stash_find_ours(&l, "main");
    CHECK(ours == 0);

    // Restore (pop).
    ChgStashReq p = {};
    snprintf(p.repo, sizeof(p.repo), "%s", dir);
    p.op = CHG_STASH_POP;
    p.index = ours;
    snprintf(p.sha, sizeof(p.sha), "%s", git_stash_str(&l, l.entries.data[ours].sha));
    CHECKF(chg_stash_run(&p, &res, &err), "%s", err.msg);
    CHECK(file_is(dir, "a.txt", "second\n"));
    git_stash_list_free(&l);
    CHECK(git_stash_list(dir, &l, &err) && l.entries.count == 0);

    // Discard (drop) after stashing again; a stale sha is refused.
    r.index = -1;
    r.sha[0] = 0;
    CHECKF(chg_stash_run(&r, &res, &err), "%s", err.msg);
    git_stash_list_free(&l);
    CHECK(git_stash_list(dir, &l, &err) && l.entries.count == 1);
    p.op = CHG_STASH_DROP;
    p.index = 0;
    snprintf(p.sha, sizeof(p.sha), "0000000000000000000000000000000000000000");
    CHECK(!chg_stash_run(&p, &res, &err));
    snprintf(p.sha, sizeof(p.sha), "%s", git_stash_str(&l, l.entries.data[0].sha));
    CHECKF(chg_stash_run(&p, &res, &err), "%s", err.msg);
    git_stash_list_free(&l);
    CHECK(git_stash_list(dir, &l, &err) && l.entries.count == 0);
    git_stash_list_free(&l);

    // Nothing to stash; no branch.
    CHECK(chg_stash_run(&r, &res, &err) && res.outcome == GO_NOTHING);
    r.branch[0] = 0;
    CHECK(!chg_stash_run(&r, &res, &err));
}

namespace {

// main: c.txt "base" -> "ours"; branch "feature": c.txt "theirs" + gone.txt deleted. Leaves main checked out.
void conflict_repo(const char* name, char* dir, u32 cap) {
    test_repo(name, true, dir, cap);
    commit_file(dir, "c.txt", "base\n", "base");
    commit_file(dir, "d.txt", "d\n", "d");
    test_git(dir, "switch", "-q", "-c", "feature", nullptr);
    commit_file(dir, "c.txt", "theirs\n", "theirs change");
    test_git(dir, "rm", "-q", "d.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "delete d", nullptr);
    test_git(dir, "switch", "-q", "main", nullptr);
    commit_file(dir, "c.txt", "ours\n", "ours change");
    commit_file(dir, "d.txt", "d main\n", "d main");
}

struct ConflictView {
    GitStatus st;
    GitRepoState rs;
    GitRefs refs;
    ConflictNames names;
};

void conflict_view(const char* dir, ConflictView* v) {
    Err err = {};
    CHECK(git_status(dir, nullptr, &v->st, &err));
    CHECK(git_repo_state(dir, &v->rs, &err));
    CHECK(git_branches(dir, &v->refs, &err));
    conflict_names(&v->rs, &v->st, &v->refs, &v->names);
}

void conflict_view_free(ConflictView* v) {
    git_status_free(&v->st);
    git_repo_state_free(&v->rs);
    git_refs_free(&v->refs);
    *v = {};
}

bool run(const char* dir, u8 action, u8 op, const char* path, const char* message, GitOpResult* res, Err* err) {
    ConflictReq r = {};
    snprintf(r.repo, sizeof(r.repo), "%s", dir);
    r.action = action;
    r.op = op;
    if (path) conflict_req_add_path(&r, path);
    if (message) snprintf(r.message, sizeof(r.message), "%s", message);
    const bool ok = conflict_run(&r, res, err);
    conflict_req_free(&r);
    return ok;
}

}  // namespace

TEST(test_conflicts_merge, "conflicts: merge names, markers, take sides, continue with message") {
    char dir[1024];
    conflict_repo("cf_merge", dir, sizeof(dir));
    GitOpResult res;
    Err err = {};
    CHECK(git_merge(dir, "feature", &res, &err) && res.outcome == GO_CONFLICTS);
    ConflictView v = {};
    conflict_view(dir, &v);
    CHECK(v.rs.op == GIT_OP_MERGE && v.st.conflicted == 2);
    CHECKF(!strcmp(v.names.ours, "main") && !strcmp(v.names.theirs, "feature"), "%s / %s", v.names.ours, v.names.theirs);
    char msg[512];
    conflict_merge_message(git_state_str(&v.rs, v.rs.message), msg, sizeof(msg));
    CHECKF(!strcmp(msg, "Merge branch 'feature'"), "[%s]", msg);
    conflict_view_free(&v);
    const char* paths[] = { "c.txt", "d.txt" };
    u32 marks[2];
    conflict_markers_run(dir, paths, 2, marks);
    CHECK(marks[0] == 1 && marks[1] == 0);

    // Continue refuses while c.txt has markers; d.txt (deleted by them) -> take theirs = delete.
    CHECK(!run(dir, CONFLICT_CONTINUE, GIT_OP_MERGE, nullptr, "Merge it", &res, &err));
    CHECKF(run(dir, CONFLICT_TAKE_THEIRS, GIT_OP_MERGE, "d.txt", nullptr, &res, &err), "%s", err.msg);
    CHECK(!test_exists(dir, "d.txt"));
    test_write(dir, "c.txt", "resolved\n");
    conflict_markers_run(dir, paths, 1, marks);
    CHECK(marks[0] == 0);
    CHECKF(run(dir, CONFLICT_CONTINUE, GIT_OP_MERGE, "c.txt", "Merge feature, resolved", &res, &err), "%s", err.msg);
    CHECK(out_is(dir, "Merge feature, resolved", "log", "-1", "--format=%B"));
    CHECK(test_git(dir, "rev-parse", "-q", "--verify", "HEAD^2", nullptr));
    CHECK(out_is(dir, "resolved", "show", "HEAD:c.txt"));
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(!run(dir, CONFLICT_ABORT, GIT_OP_NONE, nullptr, nullptr, &res, &err));
}

TEST(test_conflicts_rebase, "conflicts: rebase names are swapped (ours = onto), take ours, abort / continue") {
    char dir[1024];
    conflict_repo("cf_rebase", dir, sizeof(dir));
    test_git(dir, "switch", "-q", "feature", nullptr);
    GitOpResult res;
    Err err = {};
    CHECK(git_rebase(dir, "main", &res, &err) && res.outcome == GO_CONFLICTS);
    ConflictView v = {};
    conflict_view(dir, &v);
    CHECK(v.rs.op == GIT_OP_REBASE);
    CHECKF(!strcmp(v.names.ours, "main") && !strcmp(v.names.theirs, "feature"), "%s / %s", v.names.ours, v.names.theirs);
    conflict_view_free(&v);
    CHECKF(run(dir, CONFLICT_ABORT, GIT_OP_REBASE, nullptr, nullptr, &res, &err), "%s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && file_is(dir, "c.txt", "theirs\n"));

    // Again: "Use main's version" (= ours in a rebase) for c.txt, then continue until done.
    CHECK(git_rebase(dir, "main", &res, &err) && res.outcome == GO_CONFLICTS);
    CHECKF(run(dir, CONFLICT_TAKE_OURS, GIT_OP_REBASE, "c.txt", nullptr, &res, &err), "%s", err.msg);
    CHECK(file_is(dir, "c.txt", "ours\n"));
    for (int step = 0; step < 4 && git_seq_in_progress(dir) == GSEQ_REBASE; ++step) {
        Vec<char> un = {};
        test_git_out(dir, &un, "diff", "--name-only", "--diff-filter=U", nullptr);
        if (un.data && strstr(un.data, "d.txt")) {
            CHECKF(run(dir, CONFLICT_TAKE_THEIRS, GIT_OP_REBASE, "d.txt", nullptr, &res, &err), "%s", err.msg);
        }
        vec_free(&un);
        if (!run(dir, CONFLICT_CONTINUE, GIT_OP_REBASE, nullptr, nullptr, &res, &err)) {
            // The c.txt commit became empty after taking main's version: skip it.
            CHECKF(run(dir, CONFLICT_SKIP, GIT_OP_REBASE, nullptr, nullptr, &res, &err), "%s", err.msg);
        }
    }
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(file_is(dir, "c.txt", "ours\n") && !test_exists(dir, "d.txt"));
}

TEST(test_conflicts_cherry_stash, "conflicts: cherry-pick names + mark resolved; stash pop conflict names") {
    char dir[1024];
    conflict_repo("cf_pick", dir, sizeof(dir));
    Vec<char> sha = {};
    test_git_out(dir, &sha, "rev-parse", "feature~1", nullptr);
    GitOpResult res;
    Err err = {};
    const char* shas[] = { sha.data };
    CHECK(git_cherry_pick(dir, shas, 1, false, &res, &err) && res.outcome == GO_CONFLICTS);
    ConflictView v = {};
    conflict_view(dir, &v);
    char want[32];
    snprintf(want, sizeof(want), "commit %.7s", sha.data);
    CHECKF(v.rs.op == GIT_OP_CHERRY_PICK && !strcmp(v.names.ours, "main") && !strcmp(v.names.theirs, want), "%s / %s",
           v.names.ours, v.names.theirs);
    conflict_view_free(&v);
    test_write(dir, "c.txt", "both\n");
    CHECKF(run(dir, CONFLICT_MARK_RESOLVED, GIT_OP_CHERRY_PICK, "c.txt", nullptr, &res, &err), "%s", err.msg);
    CHECKF(run(dir, CONFLICT_CONTINUE, GIT_OP_CHERRY_PICK, nullptr, nullptr, &res, &err), "%s", err.msg);
    CHECK(out_is(dir, "theirs change", "log", "-1", "--format=%s"));
    vec_free(&sha);

    // Stash pop conflict: no operation in progress, theirs = the stash.
    test_write(dir, "c.txt", "stashed\n");
    test_git(dir, "stash", "push", "-q", nullptr);
    commit_file(dir, "c.txt", "moved on\n", "moved on");
    CHECK(git_stash_pop(dir, 0, nullptr, &res, &err) && res.outcome == GO_CONFLICTS);
    conflict_view(dir, &v);
    CHECK(v.rs.op == GIT_OP_NONE && v.st.conflicted == 1);
    CHECKF(!strcmp(v.names.ours, "main") && !strcmp(v.names.theirs, "the stash"), "%s / %s", v.names.ours, v.names.theirs);
    conflict_view_free(&v);
    CHECKF(run(dir, CONFLICT_TAKE_THEIRS, GIT_OP_NONE, "c.txt", nullptr, &res, &err), "%s", err.msg);
    CHECK(file_is(dir, "c.txt", "stashed\n"));
    CHECK(!run(dir, CONFLICT_CONTINUE, GIT_OP_NONE, nullptr, nullptr, &res, &err));
}
