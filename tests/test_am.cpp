// `git am` in progress: continue / skip / abort through git_seq_* (GSEQ_AM) and the conflicts view's task body.
#include "test.h"
#include "app/conflicts_logic.h"
#include "git/git.h"
#include "git/merge.h"
#include "git/repo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

void am_commit(const char* dir, const char* rel, const char* text, const char* msg) {
    test_write(dir, rel, text);
    test_git(dir, "add", "--", rel, nullptr);
    test_git(dir, "commit", "-q", "-m", msg, nullptr);
}

bool am_file_is(const char* dir, const char* rel, const char* want) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && strcmp(v.data, want) == 0;
    if (!ok) fprintf(stderr, "    %s = '%s', want '%s'\n", rel, v.data ? v.data : "(missing)", want);
    vec_free(&v);
    return ok;
}

// main: c.txt "ours" (base "base"); a patch of branch "theirs" (c.txt "theirs") applied with `git am -3`: stops with
// c.txt conflicted. `two` adds a second, clean patch after it.
bool am_conflict_repo(const char* name, bool two, char* dir, u32 cap) {
    test_repo(name, true, dir, cap);
    am_commit(dir, "c.txt", "base\n", "base");
    test_git(dir, "switch", "-q", "-c", "theirs", nullptr);
    am_commit(dir, "c.txt", "theirs\n", "theirs change");
    if (two) am_commit(dir, "d.txt", "d\n", "second patch");
    test_git(dir, "switch", "-q", "main", nullptr);
    am_commit(dir, "c.txt", "ours\n", "ours change");
    char out_dir[1100];
    snprintf(out_dir, sizeof(out_dir), "%s/.git/test-patches", dir);
    test_git(dir, "format-patch", "-q", "-o", out_dir, "main..theirs", nullptr);
    char patch[1200], patch2[1200];
    snprintf(patch, sizeof(patch), "%s/0001-theirs-change.patch", out_dir);
    snprintf(patch2, sizeof(patch2), "%s/0002-second-patch.patch", out_dir);
    const char* args[] = { "am", "-3", "--", patch, patch2 };
    ProcResult r;
    const bool ok = git_simple(dir, args, two ? 5 : 4, &r);
    proc_result_free(&r);
    return !ok;     // stops with the conflict
}

bool am_subject_is(const char* dir, const char* want) {
    Vec<char> o = {};
    const bool ok = test_git_out(dir, &o, "log", "-1", "--format=%s", nullptr) && o.data && !strcmp(o.data, want);
    if (!ok) fprintf(stderr, "    HEAD subject '%s', want '%s'\n", o.data ? o.data : "", want);
    vec_free(&o);
    return ok;
}

} // namespace

TEST(test_am_continue_skip_abort, "git am: in progress, continue / skip / abort") {
    char dir[1024];
    GitOpResult res;
    Err err = {};
    CHECK(am_conflict_repo("amc", true, dir, sizeof(dir)));
    CHECK(git_seq_in_progress(dir) == GSEQ_AM);
    CHECK(!strcmp(git_seq_name(GSEQ_AM), "am"));
    CHECK(!git_seq_continue(dir, GSEQ_AUTO, &res, &err) && res.fail == GF_UNMERGED);
    CHECKF(git_conflict_take(dir, "c.txt", GCS_THEIRS, &err), "take theirs: %s", err.msg);
    CHECKF(git_seq_continue(dir, GSEQ_AUTO, &res, &err), "continue: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(am_file_is(dir, "c.txt", "theirs\n") && am_file_is(dir, "d.txt", "d\n"));
    CHECK(am_subject_is(dir, "second patch"));

    CHECK(am_conflict_repo("ams", true, dir, sizeof(dir)));
    CHECKF(git_seq_skip(dir, GSEQ_AUTO, &res, &err), "skip: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE);
    CHECK(am_file_is(dir, "c.txt", "ours\n") && am_file_is(dir, "d.txt", "d\n"));

    CHECK(am_conflict_repo("ama", false, dir, sizeof(dir)));
    CHECKF(git_seq_abort(dir, GSEQ_AM, &res, &err), "abort: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && am_file_is(dir, "c.txt", "ours\n"));
    CHECK(am_subject_is(dir, "ours change"));
}

TEST(test_am_conflicts_logic, "git am: conflicts view continue / abort tasks") {
    char dir[1024];
    CHECK(conflict_seq_op(GIT_OP_AM) == GSEQ_AM);
    CHECK(am_conflict_repo("amv", false, dir, sizeof(dir)));
    test_write(dir, "c.txt", "resolved\n");
    ConflictReq* r = (ConflictReq*)calloc(1, sizeof(ConflictReq));
    snprintf(r->repo, sizeof(r->repo), "%s", dir);
    r->action = CONFLICT_CONTINUE;
    r->op = GIT_OP_AM;
    conflict_req_add_path(r, "c.txt");
    GitOpResult res;
    Err err = {};
    CHECKF(conflict_run(r, &res, &err), "continue: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && am_subject_is(dir, "theirs change"));
    CHECK(am_file_is(dir, "c.txt", "resolved\n"));
    conflict_req_free(r);

    CHECK(am_conflict_repo("amv2", false, dir, sizeof(dir)));
    *r = {};
    snprintf(r->repo, sizeof(r->repo), "%s", dir);
    r->action = CONFLICT_ABORT;
    r->op = GIT_OP_AM;
    CHECKF(conflict_run(r, &res, &err), "abort: %s", err.msg);
    CHECK(git_seq_in_progress(dir) == GSEQ_NONE && am_file_is(dir, "c.txt", "ours\n"));
    conflict_req_free(r);
    free(r);
}
