#include "test.h"
#include "core/file.h"
#include "git/git.h"
#include "git/index.h"
#include "git/patch.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

// ---- selection helpers ----

static const char k_two_hunks[] =
    "diff --git a/f.txt b/f.txt\n"
    "--- a/f.txt\n"
    "+++ b/f.txt\n"
    "@@ -1,3 +1,3 @@\n"
    " a\n"
    "-b\n"
    "+B\n"
    " c\n"
    "@@ -10,3 +10,4 @@\n"
    " j\n"
    "+k1\n"
    "+k2\n"
    "-k\n"
    " l\n";

TEST(test_patch_selection, "patch: selection helpers") {
    DiffFile f;
    Err err;
    CHECK(diff_parse(k_two_hunks, sizeof(k_two_hunks) - 1, nullptr, &f, &err));
    DiffSelection s = {};
    CHECK(diff_sel_init(&s, &f, true));
    CHECK(diff_sel_selectable(&f) == 5 && diff_sel_count(&s, &f) == 5 && diff_sel_state(&s, &f) == DSS_ALL);
    diff_sel_toggle_line(&s, &f, 2);                    // -b off
    CHECK(diff_sel_state(&s, &f) == DSS_PARTIAL && diff_sel_hunk_state(&s, &f, 0) == DSS_PARTIAL);
    CHECK(diff_sel_hunk_state(&s, &f, 1) == DSS_ALL);
    diff_sel_toggle_line(&s, &f, 1);                    // context: not selectable
    CHECK(!diff_sel_get(&s, 1) && diff_sel_count(&s, &f) == 4);
    diff_sel_toggle_hunk(&s, &f, 0);                    // partial -> all
    CHECK(diff_sel_hunk_state(&s, &f, 0) == DSS_ALL);
    diff_sel_toggle_hunk(&s, &f, 0);                    // all -> none
    CHECK(diff_sel_hunk_state(&s, &f, 0) == DSS_NONE && diff_sel_count(&s, &f) == 3);
    diff_sel_set_all(&s, &f, false);
    CHECK(diff_sel_state(&s, &f) == DSS_NONE);
    diff_sel_set_range(&s, &f, 11, 6, true);            // reversed range over hunk 2 (lines 6..11)
    CHECK(diff_sel_count(&s, &f) == 3 && diff_sel_hunk_state(&s, &f, 1) == DSS_ALL);
    diff_sel_set(&s, &f, 999, true);                    // out of range: ignored
    CHECK(diff_sel_count(&s, &f) == 3);
    diff_sel_toggle_hunk(&s, &f, 7);                    // no such hunk
    diff_sel_free(&s);
    diff_file_free(&f);
}

TEST(test_patch_text, "patch: stage / discard patch text") {
    DiffFile f;
    Err err;
    CHECK(diff_parse(k_two_hunks, sizeof(k_two_hunks) - 1, nullptr, &f, &err));
    DiffSelection s = {};
    diff_sel_init(&s, &f, false);
    diff_sel_set(&s, &f, 7, true);      // +k1 only
    Vec<char> p = {};
    CHECK(patch_build_stage(&f, &s, &p, &err));
    const char* want_stage =
        "diff --git a/f.txt b/f.txt\n"
        "--- a/f.txt\n"
        "+++ b/f.txt\n"
        "@@ -10,3 +10,4 @@\n"
        " j\n"
        "+k1\n"
        " k\n"
        " l\n";
    CHECKF(p.data && !strcmp(p.data, want_stage), "stage patch:\n%s", p.data ? p.data : "");
    CHECK(patch_build_discard(&f, &s, &p, &err));
    const char* want_discard =
        "diff --git a/f.txt b/f.txt\n"
        "--- a/f.txt\n"
        "+++ b/f.txt\n"
        "@@ -10,3 +10,4 @@\n"
        " j\n"
        "+k1\n"
        " k2\n"
        " l\n";
    CHECKF(p.data && !strcmp(p.data, want_discard), "discard patch:\n%s", p.data ? p.data : "");
    diff_sel_set_all(&s, &f, false);
    CHECK(patch_build_stage(&f, &s, &p, &err) && p.count == 0);

    // Selection made for another diff is refused; binary files have no lines.
    DiffSelection wrong = {};
    wrong.line_count = 3;
    CHECK(!patch_build_stage(&f, &wrong, &p, &err));
    vec_free(&p);
    diff_sel_free(&s);
    diff_file_free(&f);

    Vec<char> q = {};
    patch_put_path(&q, "b/", "a b\"\\\xc3\xa4.txt");
    CHECK(q.data && !strcmp(q.data, "\"b/a b\\\"\\\\\\303\\244.txt\""));
    q.count = 0;
    patch_put_path(&q, "a/", "plain/\xc3\xa4.txt");
    CHECK(q.data && !strcmp(q.data, "a/plain/\xc3\xa4.txt"));
    vec_free(&q);
}

// ---- exhaustive scenarios against real git ----

namespace {

struct PatchScenario {
    const char* name;
    const char* path;           // working-tree path
    const char* old_path;       // rename source (staged with git mv), else null
    const char* base;           // committed content; null = not in HEAD (untracked file)
    const char* now;            // working-tree content; null = deleted
    bool autocrlf;              // core.autocrlf=true: CRLF in the working tree, LF in the index
};

bool index_blob(const char* dir, const char* path, Vec<char>* out) {
    char spec[1024];
    snprintf(spec, sizeof(spec), ":%s", path);
    const char* args[] = { "cat-file", "blob", spec };
    ProcResult r;
    const bool ok = git_simple(dir, args, 3, &r);
    out->count = 0;
    if (ok) {
        vec_reserve(out, r.out.count + 1);
        memcpy(out->data, r.out.data, r.out.count + 1);
        out->count = r.out.count;
    }
    proc_result_free(&r);
    return ok;
}

void delete_file(const char* dir, const char* rel) {
    char p[2048];
    test_path(dir, rel, p, sizeof(p));
    wchar_t w[2048];
    wide_from_utf8(w, ARRAY_COUNT(w), p);
    DeleteFileW(w);
}

void set_worktree(const char* dir, const PatchScenario* sc) {
    if (sc->now) test_write(dir, sc->path, sc->now);
    else delete_file(dir, sc->path);
}

u32 change_ordinal_count(const DiffFile* f) { return diff_sel_selectable(f); }

// The file content the selection should produce, from a whole-file diff (one hunk with all lines): staging keeps
// context, unselected '-' and selected '+'; discarding keeps context, unselected '+' and selected '-'. A line that
// had no newline gets one unless it ends the result.
void oracle(const DiffFile* full, u64 mask, bool discard, Vec<char>* out) {
    out->count = 0;
    struct Keep { u32 line; bool noeol; };
    Vec<Keep> keep = {};
    u32 ord = 0;
    for (u32 i = 0; i < full->lines.count; ++i) {
        const DiffLine* l = &full->lines.data[i];
        if (l->kind == DL_HUNK || l->kind == DL_NO_NEWLINE) continue;
        bool in = true;
        if (l->kind != DL_CONTEXT) {
            const bool sel = (mask >> ord++) & 1;
            in = l->kind == DL_ADD ? (discard ? !sel : sel) : (discard ? sel : !sel);
        }
        const bool noeol = i + 1 < full->lines.count && full->lines.data[i + 1].kind == DL_NO_NEWLINE;
        if (in) vec_push(&keep, Keep{ i, noeol });
    }
    for (u32 k = 0; k < keep.count; ++k) {
        const DiffLine* l = &full->lines.data[keep.data[k].line];
        vec_reserve(out, out->count + l->len + 2);
        memcpy(out->data + out->count, diff_str(full, l->text), l->len);
        out->count += l->len;
        if (!keep.data[k].noeol || k + 1 < keep.count) out->data[out->count++] = '\n';
    }
    vec_reserve(out, out->count + 1);
    out->data[out->count] = 0;
    vec_free(&keep);
}

bool any_kind_selected(const DiffFile* full, u64 mask, u8 kind) {
    u32 ord = 0;
    for (u32 i = 0; i < full->lines.count; ++i) {
        const u8 k = full->lines.data[i].kind;
        if (k != DL_ADD && k != DL_DEL) continue;
        if (((mask >> ord++) & 1) && k == kind) return true;
    }
    return false;
}

bool same(const Vec<char>* a, const Vec<char>* b) { return a->count == b->count && (!a->count || memcmp(a->data, b->data, a->count) == 0); }

void show(const char* what, const Vec<char>* got, const Vec<char>* want, const char* name, u64 mask) {
    CHECKF(false, "%s %s mask %llx:\n--- got (%u bytes)\n%.*s\n--- want (%u bytes)\n%.*s", name, what,
           (unsigned long long)mask, got->count, (int)got->count, got->data ? got->data : "", want->count,
           (int)want->count, want->data ? want->data : "");
}

bool load_diff(const char* dir, const PatchScenario* sc, i32 context, DiffFile* f) {
    DiffOpts o = {};
    o.context = context;
    Err err = {};
    const bool ok = sc->base || sc->old_path ? git_diff_worktree(dir, sc->path, sc->old_path, &o, f, &err)
                                             : git_diff_untracked(dir, sc->path, &o, f, &err);
    CHECKF(ok, "%s: diff failed: %s", sc->name, err.msg);
    return ok;
}

void run_scenario(const PatchScenario* sc) {
    char dir[1024];
    test_repo(sc->name, true, dir, sizeof(dir));
    if (sc->autocrlf) test_git(dir, "config", "core.autocrlf", "true", nullptr);
    if (sc->base) {
        test_write(dir, sc->old_path ? sc->old_path : sc->path, sc->base);
        test_git(dir, "add", "-A", nullptr);
        test_git(dir, "commit", "-q", "-m", "base", nullptr);
    }
    if (sc->old_path) test_git(dir, "mv", sc->old_path, sc->path, nullptr);
    set_worktree(dir, sc);

    DiffFile diff = {}, full = {};
    if (!load_diff(dir, sc, -1, &diff) || !load_diff(dir, sc, 100000, &full)) {
        diff_file_free(&diff);
        diff_file_free(&full);
        return;
    }
    const u32 k = change_ordinal_count(&diff);
    CHECKF(k == change_ordinal_count(&full) && k > 0 && k < 60, "%s: %u change lines", sc->name, k);
    if (sc->old_path) CHECKF(diff.status == DFS_RENAMED, "%s: not a rename", sc->name);

    // Selections: every subset of small diffs; otherwise none, all, each line alone, all but each line, alternating.
    Vec<u64> masks = {};
    const u64 all = k >= 64 ? ~0ull : (1ull << k) - 1;
    if (k <= 3) {
        for (u64 m = 0; m <= all; ++m) vec_push(&masks, m);
    } else {
        vec_push(&masks, 0ull);
        vec_push(&masks, all);
        for (u32 i = 0; i < k; ++i) {
            vec_push(&masks, 1ull << i);
            vec_push(&masks, all & ~(1ull << i));
        }
        vec_push(&masks, all & 0x5555555555555555ull);
        vec_push(&masks, all & 0xAAAAAAAAAAAAAAAAull);
    }

    Vec<char> got = {}, want = {}, now = {};
    DiffSelection sel = {};
    for (u32 mi = 0; mi < masks.count && g_failures < 50; ++mi) {
        const u64 mask = masks.data[mi];
        diff_sel_init(&sel, &diff, false);
        u32 ord = 0;
        for (u32 i = 0; i < diff.lines.count; ++i)
            if (diff.lines.data[i].kind == DL_ADD || diff.lines.data[i].kind == DL_DEL)
                diff_sel_set(&sel, &diff, i, (mask >> ord++) & 1);

        // Stage: the index gets HEAD + the selection; the working tree is untouched.
        GitIndexEntry e = { sc->path, sc->old_path, &diff, &sel, DSS_PARTIAL };
        Err err = {};
        CHECKF(git_index_prepare_commit(dir, &e, 1, &err), "%s mask %llx: stage failed: %s", sc->name,
               (unsigned long long)mask, err.msg);
        oracle(&full, mask, false, &want);
        const bool in_index = index_blob(dir, sc->path, &got);
        bool want_entry = true;
        if (!sc->base && !sc->old_path) want_entry = any_kind_selected(&full, mask, DL_ADD);   // new file
        if (!sc->now) want_entry = mask != all;                                                // deleted file
        if (sc->old_path) want_entry = mask != 0;                                              // rename
        if (sc->old_path) {
            Vec<char> old = {};
            const bool old_in = index_blob(dir, sc->old_path, &old);
            CHECKF(old_in == (mask == 0), "%s mask %llx: old path in index = %d", sc->name, (unsigned long long)mask, old_in);
            vec_free(&old);
        }
        CHECKF(in_index == want_entry, "%s mask %llx: %s in index = %d, want %d", sc->name, (unsigned long long)mask,
               sc->path, in_index, want_entry);
        if (in_index && want_entry && !(sc->old_path && mask == 0) && !same(&got, &want)) show("staged", &got, &want, sc->name, mask);
        if (sc->now) {
            test_read(dir, sc->path, &now);
            CHECKF(now.count == strlen(sc->now) && !memcmp(now.data, sc->now, now.count), "%s: staging changed the working tree", sc->name);
        }

        // Discard: the working tree loses exactly the selection.
        set_worktree(dir, sc);
        CHECKF(git_discard_lines(dir, &diff, &sel, &err), "%s mask %llx: discard failed: %s", sc->name,
               (unsigned long long)mask, err.msg);
        oracle(&full, mask, true, &want);
        if (sc->autocrlf) {     // the diff is in index form (LF); the working tree gets CRLF back
            Vec<char> crlf = {};
            for (u32 i = 0; i < want.count; ++i) {
                if (want.data[i] == '\n') vec_push(&crlf, '\r');
                vec_push(&crlf, want.data[i]);
            }
            vec_push(&crlf, '\0');
            --crlf.count;
            vec_free(&want);
            want = crlf;
        }
        const bool exists = test_read(dir, sc->path, &got);
        const bool want_exists = sc->now || mask != 0;
        CHECKF(exists == want_exists, "%s mask %llx: file exists = %d after discard", sc->name, (unsigned long long)mask, exists);
        if (exists && want_exists && !same(&got, &want)) show("discarded", &got, &want, sc->name, mask);
        set_worktree(dir, sc);
    }
    diff_sel_free(&sel);
    vec_free(&masks);
    vec_free(&got);
    vec_free(&want);
    vec_free(&now);
    diff_file_free(&diff);
    diff_file_free(&full);
}

const char k_30[] = "L1\nL2\nL3\nL4\nL5\nL6\nL7\nL8\nL9\nL10\nL11\nL12\nL13\nL14\nL15\nL16\nL17\nL18\nL19\nL20\n"
                    "L21\nL22\nL23\nL24\nL25\nL26\nL27\nL28\nL29\nL30\n";
const char k_30_changed[] = "L1\nX2\nL3\nL4\nL5\nL6\nL7\nL8\nL9\nL10\nL11\nL12\nL13\nL14\nX15\nNEW\nL16\nL17\nL18\nL19\nL20\n"
                            "L21\nL22\nL23\nL24\nL25\nL26\nL27\nL28\nX29\nL30\n";
const char k_12[] = "r1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\nr10\nr11\nr12\n";

const PatchScenario k_scenarios[] = {
    { "p_hunks", "f.txt", nullptr, k_30, k_30_changed },
    { "p_adjacent", "f.txt", nullptr, "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n", "1\n2\n3\nX\nY\n7\nZ\n8\n9\n10\n" },
    { "p_only_del", "f.txt", nullptr, k_12, "r1\nr4\nr5\nr6\nr7\nr8\nr10\nr11\nr12\n" },
    { "p_only_add", "f.txt", nullptr, "a\nb\nc\nd\ne\nf\n", "t1\nt2\na\nb\nc\nm\nd\ne\nf\nz1\nz2\n" },
    { "p_mixed", "f.txt", nullptr, "1\n2\n3\n4\n5\n6\n7\n8\n", "2\n3\nfour\n5\n6\n7\n8\n9\n" },
    { "p_eol_old", "f.txt", nullptr, "a\nb\nc", "a\nB\nc\nd\n" },
    { "p_eol_new", "f.txt", nullptr, "a\nb\nc\n", "a\nb\nC" },
    { "p_eol_drop", "f.txt", nullptr, "a\nb\nc\n", "a\nb\nc" },
    { "p_eol_both", "f.txt", nullptr, "x\na\nb", "y\na\nc" },
    { "p_one_line", "f.txt", nullptr, "only", "changed\n" },
    { "p_crlf", "f.txt", nullptr, "a\r\nb\r\nc\r\nd\r\n", "a\r\nB\r\nc\r\nd\r\ne\r\n" },
    { "p_autocrlf", "f.txt", nullptr, "a\r\nb\r\nc\r\nd\r\n", "a\r\nB\r\nc\r\nd\r\ne\r\n", true },
    { "p_from_empty", "f.txt", nullptr, "", "a\nb\n" },
    { "p_to_empty", "f.txt", nullptr, "a\nb\n", "" },
    { "p_new", "dir/new file.txt", nullptr, nullptr, "n1\nn2\nn3\nn4" },
    { "p_new_eol", "n.txt", nullptr, nullptr, "n1\nn2\n" },
    { "p_deleted", "d.txt", nullptr, "d1\nd2\nd3\n", nullptr },
    { "p_renamed", "r new.txt", "r_old.txt", k_12, "r1\nr2\nR3\nr4\nr5\nr6\nr7\nr8\nr9\nr10\nr11\nr12\nr13\n" },
};

}  // namespace

// Scenarios run on a few worker threads (each in its own repository): also checks the layer is thread-safe. CHECK's
// counters are plain globals; a lost increment can only undercount, never hide every failure.
static std::atomic<u32> s_next_scenario;

static DWORD WINAPI scenario_worker(void*) {
    for (;;) {
        const u32 i = s_next_scenario.fetch_add(1);
        if (i >= ARRAY_COUNT(k_scenarios)) return 0;
        run_scenario(&k_scenarios[i]);
    }
}

TEST(test_patch_scenarios, "patch: stage + discard every selection vs real git") {
    s_next_scenario = 0;
    HANDLE threads[4];
    u32 n = 0;
    for (u32 i = 0; i < ARRAY_COUNT(threads); ++i)
        if ((threads[n] = CreateThread(nullptr, 0, scenario_worker, nullptr, 0, nullptr)) != nullptr) ++n;
    if (!n) scenario_worker(nullptr);
    WaitForMultipleObjects(n, threads, TRUE, INFINITE);
    for (u32 i = 0; i < n; ++i) CloseHandle(threads[i]);
}
