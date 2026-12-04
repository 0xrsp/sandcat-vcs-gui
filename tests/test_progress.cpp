#include "test.h"
#include "git/progress.h"
#include <math.h>
#include <string.h>

// Recorded from git 2.56 (`git clone --progress file:///...`, `git push --progress`), shortened per phase. Remote
// lines carry git's space padding; one uses the "\x1b[K" erase-line suffix git sends to terminals.
static const char k_clone_transcript[] =
    "Cloning into 'cl'...\n"
    "remote: Enumerating objects: 302, done.        \n"
    "remote: Counting objects:   0% (1/302)        \r"
    "remote: Counting objects:  50% (151/302)        \r"
    "remote: Counting objects: 100% (302/302)        \r"
    "remote: Counting objects: 100% (302/302), done.        \n"
    "remote: Compressing objects:   0% (1/302)        \r"
    "remote: Compressing objects:  51% (155/302)\x1b[K\r"
    "remote: Compressing objects: 100% (302/302), done.        \n"
    "remote: Total 302 (delta 10), reused 302 (delta 0), pack-reused 0 (from 0)        \n"
    "Receiving objects:   0% (1/302)\r"
    "Receiving objects:  33% (100/302), 1.20 MiB | 2.40 MiB/s\r"
    "Receiving objects:  66% (200/302), 2.40 MiB | 2.40 MiB/s\r"
    "Receiving objects: 100% (302/302), 3.60 MiB | 2.40 MiB/s, done.\n"
    "Resolving deltas:   0% (0/10)\r"
    "Resolving deltas: 100% (10/10), done.\n"
    "Updating files:  50% (150/300)\r"
    "Updating files: 100% (300/300), done.\n";

static const char k_push_transcript[] =
    "Enumerating objects: 302, done.\n"
    "Counting objects:   0% (1/302)\r"
    "Counting objects: 100% (302/302), done.\r\n"
    "Delta compression using up to 16 threads\n"
    "Compressing objects:   0% (1/302)\r"
    "Compressing objects: 100% (302/302), done.\n"
    "Writing objects:   0% (1/302)\r"
    "Writing objects:  50% (151/302)\r"
    "Writing objects: 100% (302/302), 16.64 KiB | 279.00 KiB/s, done.\n"
    "Total 302 (delta 0), reused 0 (delta 0), pack-reused 0 (from 0)\n"
    "remote: Resolving deltas: 100% (5/5), completed with 2 local objects.        \n"
    "To https://example.com/o/r.git\n"
    " * [new branch]      main -> main\n";

namespace {
struct Rec {
    u32 calls;
    f32 last;
    bool monotonic;
    bool text_clean;
};
void rec_cb(void* user, f32 fraction, const char* text) {
    Rec* r = (Rec*)user;
    if (r->calls && fraction + 1e-6f < r->last) r->monotonic = false;
    for (const char* p = text; *p; ++p)
        if ((u8)*p < 0x20) r->text_clean = false;
    r->last = fraction;
    ++r->calls;
}
u32 rng(u32* s) {
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}
} // namespace

TEST(test_progress_parse_line, "progress parse line") {
    GitProgressLine l;
    const char* s = "Receiving objects:  45% (450/1000), 1.20 MiB | 300.00 KiB/s";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l));
    CHECK(l.phase == GPP_RECEIVE && !l.remote && l.has_percent && l.percent == 45 && l.cur == 450 && l.total == 1000 && !l.done);
    s = "remote: Compressing objects: 100% (302/302), done.        ";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l));
    CHECK(l.phase == GPP_REMOTE_COMPRESS && l.remote && l.percent == 100 && l.done);
    s = "remote: Resolving deltas:  10% (1/10)\x1b[K";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l));
    CHECK(l.phase == GPP_REMOTE_RESOLVE && l.cur == 1 && l.total == 10);
    s = "Enumerating objects: 302, done.";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l));
    CHECK(l.phase == GPP_ENUMERATE && !l.has_percent && l.cur == 302 && l.done);
    s = "Filtering content: 100% (3/3), 1.5 MiB | 1 MiB/s, done.";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l));
    CHECK(l.phase == GPP_LFS_FILTER && l.done);
    s = "Uploading LFS objects:  50% (1/2), 10 KB | 0 B/s";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l));
    CHECK(l.phase == GPP_LFS_UPLOAD && l.percent == 50);
    s = "Checking out files:  10% (1/10)";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l) && l.phase == GPP_CHECKOUT);
    s = "Some new phase: 12% (1/8)";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l) && l.phase == GPP_NONE && l.percent == 12);
    // Not progress lines.
    const char* bad[] = { "Cloning into 'x'...", "To https://example.com/x.git", "fatal: unable to access: x",
                          "", ":", "remote:", "Receiving objects: abc", "Total 3 (delta 0)" };
    for (const char* b : bad) CHECKF(!git_progress_parse_line(b, (u32)strlen(b), &l), "parsed: %s", b);
    // Saturation instead of overflow.
    s = "Receiving objects: 999999999999999999999999% (99999999999999999999999/1)";
    CHECK(git_progress_parse_line(s, (u32)strlen(s), &l) && l.percent == 100);
}

static void run_chunked(const char* data, u32 len, u8 op, u32 seed, GitProgress* p, Rec* rec) {
    *rec = { 0, 0, true, true };
    git_progress_init(p, op, rec_cb, rec);
    u32 s = seed;
    for (u32 i = 0; i < len;) {
        u32 n = seed ? 1 + rng(&s) % 17 : len;
        if (n > len - i) n = len - i;
        git_progress_feed(p, data + i, n);
        i += n;
    }
}

TEST(test_progress_clone_chunks, "progress clone transcript, random chunks") {
    const u32 len = (u32)strlen(k_clone_transcript);
    GitProgress whole;
    Rec rw;
    run_chunked(k_clone_transcript, len, GPO_CLONE, 0, &whole, &rw);
    CHECK(rw.monotonic && rw.text_clean);
    CHECKF(fabsf(whole.fraction - 1.0f) < 1e-4f, "fraction %f", whole.fraction);
    CHECK(whole.phase == GPP_CHECKOUT);
    CHECK(strcmp(whole.text, "Updating files: 100% (300/300), done.") == 0);
    for (u32 seed = 1; seed < 40; ++seed) {
        GitProgress p;
        Rec r;
        run_chunked(k_clone_transcript, len, GPO_CLONE, seed, &p, &r);
        CHECKF(r.calls == rw.calls && r.monotonic && p.fraction == whole.fraction && strcmp(p.text, whole.text) == 0,
               "seed %u: calls %u/%u fraction %f", seed, r.calls, rw.calls, p.fraction);
    }
    // Mid-stream state: after "Receiving objects: 66%".
    const char* cut = strstr(k_clone_transcript, "Receiving objects: 100%");
    GitProgress p;
    git_progress_init(&p, GPO_CLONE, nullptr, nullptr);
    git_progress_feed(&p, k_clone_transcript, (u32)(cut - k_clone_transcript));
    CHECK(p.phase == GPP_RECEIVE && p.percent == 66 && p.cur == 200 && p.total == 302);
    CHECKF(p.fraction > 0.5f && p.fraction < 0.6f, "fraction %f", p.fraction);
    CHECK(strstr(p.text, "Receiving objects:  66% (200/302)") == p.text);
    // The escape sequence never reaches the text.
    cut = strstr(k_clone_transcript, "remote: Compressing objects: 100%");
    git_progress_init(&p, GPO_CLONE, nullptr, nullptr);
    git_progress_feed(&p, k_clone_transcript, (u32)(cut - k_clone_transcript));
    CHECK(strcmp(p.text, "remote: Compressing objects: 51% (155/302)") == 0 || strcmp(p.text, "remote: Compressing objects:  51% (155/302)") == 0);
}

TEST(test_progress_push_fetch, "progress push + fetch bands") {
    GitProgress p;
    Rec r;
    run_chunked(k_push_transcript, (u32)strlen(k_push_transcript), GPO_PUSH, 7, &p, &r);
    CHECK(r.monotonic);
    CHECKF(fabsf(p.fraction - 1.0f) < 1e-4f, "push fraction %f", p.fraction);
    CHECK(strstr(p.text, "[new branch]") != nullptr);
    // Same transcript as a fetch: no push phase is in the fetch bands -> fraction stays unknown.
    run_chunked(k_push_transcript, (u32)strlen(k_push_transcript), GPO_FETCH, 7, &p, &r);
    CHECK(p.fraction < 0.0f);
    // Clone transcript as a fetch: ends after resolving (1.0), checkout lines ignored for the fraction.
    run_chunked(k_clone_transcript, (u32)strlen(k_clone_transcript), GPO_FETCH, 3, &p, &r);
    CHECKF(fabsf(p.fraction - 1.0f) < 1e-4f, "fetch fraction %f", p.fraction);
    // Generic: the current phase's own percent.
    git_progress_init(&p, GPO_GENERIC, nullptr, nullptr);
    const char* g = "Writing objects:  40% (4/10)\r";
    git_progress_feed(&p, g, (u32)strlen(g));
    CHECKF(fabsf(p.fraction - 0.4f) < 1e-4f, "generic fraction %f", p.fraction);
}

TEST(test_progress_garbage, "progress robust to garbage") {
    GitProgress p;
    Rec r = { 0, 0, true, true };
    git_progress_init(&p, GPO_CLONE, rec_cb, &r);
    u32 s = 12345;
    char buf[4096];
    for (u32 round = 0; round < 200; ++round) {
        for (u32 i = 0; i < sizeof(buf); ++i) buf[i] = (char)rng(&s);
        git_progress_feed(&p, buf, 1 + rng(&s) % sizeof(buf));
    }
    CHECK(r.text_clean);
    CHECK(p.fraction <= 1.0f);
    // A very long line without a terminator is dropped up to its end; the next line parses.
    git_progress_init(&p, GPO_FETCH, nullptr, nullptr);
    memset(buf, 'x', sizeof(buf));
    for (u32 i = 0; i < 10; ++i) git_progress_feed(&p, buf, sizeof(buf));
    const char* tail = "\nReceiving objects:  50% (5/10)\r";
    git_progress_feed(&p, tail, (u32)strlen(tail));
    CHECK(p.phase == GPP_RECEIVE && p.percent == 50 && p.lines == 1);
    // Text is cut on a UTF-8 boundary.
    char line[400];
    u32 n = 0;
    while (n + 3 < 300) {
        line[n++] = (char)0xE2;
        line[n++] = (char)0x82;
        line[n++] = (char)0xAC;     // U+20AC
    }
    line[n++] = '\n';
    git_progress_init(&p, GPO_FETCH, nullptr, nullptr);
    git_progress_feed(&p, line, n);
    const u32 tl = (u32)strlen(p.text);
    CHECK(tl > 0 && tl < sizeof(p.text) && tl % 3 == 0);
    // NUL bytes and lone escapes are dropped.
    git_progress_init(&p, GPO_FETCH, nullptr, nullptr);
    const char weird[] = "Receiving\0 objects: \x1b" "50% (5/10)\x1b[1;2\n";
    git_progress_feed(&p, weird, sizeof(weird) - 1);
    CHECK(p.lines == 1);
}

static u8 classify(const char* err_text, const char* out_text = "") {
    ProcResult r = {};
    r.started = true;
    r.exit_code = 1;
    vec_reserve(&r.err, (u32)strlen(err_text) + 1);
    memcpy(r.err.data, err_text, strlen(err_text) + 1);
    r.err.count = (u32)strlen(err_text);
    vec_reserve(&r.out, (u32)strlen(out_text) + 1);
    memcpy(r.out.data, out_text, strlen(out_text) + 1);
    r.out.count = (u32)strlen(out_text);
    const u8 k = git_fail_classify(&r);
    proc_result_free(&r);
    return k;
}

TEST(test_progress_fail_classify, "failure classification") {
    CHECK(classify("fatal: Authentication failed for 'https://github.com/o/r.git/'\n") == GF_AUTH);
    CHECK(classify("fatal: could not read Username for 'https://github.com': terminal prompts disabled\n") == GF_AUTH);
    CHECK(classify("git@github.com: Permission denied (publickey).\nfatal: Could not read from remote repository.\n") == GF_AUTH);
    CHECK(classify("remote: Permission to o/r.git denied to u.\nfatal: unable to access 'https://github.com/o/r.git/': The requested URL returned error: 403\n") == GF_AUTH);
    CHECK(classify("remote: Repository not found.\nfatal: repository 'https://github.com/o/r.git/' not found\n") == GF_REPO_NOT_FOUND);
    CHECK(classify("fatal: unable to access 'https://nohost.invalid/r.git/': Could not resolve host: nohost.invalid\n") == GF_NETWORK);
    CHECK(classify("hint: You have divergent branches and need to specify how to reconcile them.\nfatal: Need to specify how to reconcile divergent branches.\n") == GF_DIVERGED);
    CHECK(classify("fatal: Not possible to fast-forward, aborting.\n") == GF_DIVERGED);
    CHECK(classify("error: failed to push some refs to 'x'\n", "To x\n!\trefs/heads/main:refs/heads/main\t[rejected] (fetch first)\nDone\n") == GF_REJECTED);
    CHECK(classify("error: failed to push some refs to 'x'\n", "To x\n!\trefs/heads/main:refs/heads/main\t[rejected] (stale info)\nDone\n") == GF_STALE_LEASE);
    CHECK(classify("error: Your local changes to the following files would be overwritten by checkout:\n\ta.txt\n") == GF_LOCAL_CHANGES);
    CHECK(classify("error: The following untracked working tree files would be overwritten by merge:\n") == GF_LOCAL_CHANGES);
    CHECK(classify("error: the branch 'x' is not fully merged\n") == GF_NOT_FULLY_MERGED);
    CHECK(classify("fatal: a branch named 'x' already exists\n") == GF_EXISTS);
    CHECK(classify("error: Pulling is not possible because you have unmerged files.\n") == GF_UNMERGED);
    CHECK(classify("There is no tracking information for the current branch.\n") == GF_NO_UPSTREAM);
    CHECK(classify("The previous cherry-pick is now empty, possibly due to conflict resolution.\n") == GF_EMPTY);
    CHECK(classify("fatal: something else\n") == GF_ERROR);
    ProcResult r = {};
    r.started = true;
    r.cancelled = true;
    CHECK(git_fail_classify(&r) == GF_CANCELLED);
    CHECK(git_arg_ok("main") && git_arg_ok("origin/feature-x") && !git_arg_ok("--upload-pack=x") && !git_arg_ok("") &&
          !git_arg_ok(nullptr) && !git_arg_ok("a\nb"));
}
