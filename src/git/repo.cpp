#include "git/repo.h"
#include "core/file.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- shared helpers (core/text.h) ----

u32 git_text_add(Vec<char>* text, const char* s, u32 len) { return text_add(text, s, len); }

u32 git_text_add_str(Vec<char>* text, const char* s) { return text_add_str(text, s); }

bool git_str_list_contains(const GitStrList* l, const char* s) { return text_list_find(&l->items, &l->text, s) != ~0u; }

void git_str_list_free(GitStrList* l) {
    vec_free(&l->items);
    vec_free(&l->text);
}

bool git_read_file(const char* path, u32 max_bytes, Vec<char>* out, bool* truncated) {
    return text_read_file(path, max_bytes, out, truncated);
}

// ---- open / discover ----

namespace {

struct RpLine {
    const char* s;
    u32 len;
};

// Splits stdout into lines ('\n', trailing '\r' dropped). Returns the number found (at most max).
u32 split_lines(const char* data, u32 len, RpLine* lines, u32 max) {
    u32 n = 0, i = 0;
    while (i < len && n < max) {
        u32 e = i;
        while (e < len && data[e] != '\n') ++e;
        u32 l = e - i;
        if (l && data[i + l - 1] == '\r') --l;
        lines[n++] = { data + i, l };
        i = e + 1;
    }
    return n;
}

bool line_is(const RpLine& l, const char* s) { return l.len == strlen(s) && !memcmp(l.s, s, l.len); }

bool is_not_repo_message(const ProcResult* r) {
    return r->err.data && strstr(r->err.data, "not a git repository") != nullptr;
}

// rev-parse fields for repo_open, in output order. --show-toplevel / --show-prefix fail outside a working tree, so
// they come last: for bare repos (and inside .git) git dies there after printing the others.
enum { RP_GIT_DIR, RP_COMMON_DIR, RP_BARE, RP_IN_GIT_DIR, RP_SHALLOW, RP_FORMAT, RP_TOPLEVEL, RP_PREFIX, RP_COUNT };

bool run_rev_parse(const char* path, GitRepoInfo* out, bool* not_repo, Err* err) {
    *not_repo = false;
    const char* args[] = { "rev-parse", "--path-format=absolute", "--git-dir", "--git-common-dir",
                           "--is-bare-repository", "--is-inside-git-dir", "--is-shallow-repository",
                           "--show-object-format", "--show-toplevel", "--show-prefix" };
    ProcResult r;
    const bool ok = git_simple(path, args, ARRAY_COUNT(args), &r);
    RpLine lines[RP_COUNT] = {};
    // --show-prefix prints an empty line at the root, so count raw lines (a trailing "\n" ends the last one).
    const u32 n = r.out.data ? split_lines(r.out.data, r.out.count, lines, RP_COUNT) : 0;
    const bool no_worktree = n >= RP_TOPLEVEL && (line_is(lines[RP_BARE], "true") || line_is(lines[RP_IN_GIT_DIR], "true"));
    if (!(ok && n >= RP_PREFIX) && !no_worktree) {
        *not_repo = is_not_repo_message(&r);
        git_err(err, &r);
        if (err && !err->msg[0]) err_set(err, "git rev-parse returned unexpected output");
        proc_result_free(&r);
        return false;
    }
    out->git_dir = git_text_add(&out->text, lines[RP_GIT_DIR].s, lines[RP_GIT_DIR].len);
    out->common_dir = git_text_add(&out->text, lines[RP_COMMON_DIR].s, lines[RP_COMMON_DIR].len);
    out->bare = line_is(lines[RP_BARE], "true");
    out->inside_git_dir = line_is(lines[RP_IN_GIT_DIR], "true");
    out->shallow = line_is(lines[RP_SHALLOW], "true");
    out->object_format = line_is(lines[RP_FORMAT], "sha256") ? GIT_OBJECT_SHA256 : GIT_OBJECT_SHA1;
    if (ok && n >= RP_PREFIX && !out->bare && !out->inside_git_dir) {
        out->toplevel = git_text_add(&out->text, lines[RP_TOPLEVEL].s, lines[RP_TOPLEVEL].len);
        if (n > RP_PREFIX) out->prefix = git_text_add(&out->text, lines[RP_PREFIX].s, lines[RP_PREFIX].len);
    }
    proc_result_free(&r);
    return true;
}

// HEAD: symbolic ref (exit 1 = detached) and the commit it points at (exit 1 = unborn).
bool read_head(const char* path, GitRepoInfo* out, Err* err) {
    const char* sym[] = { "symbolic-ref", "-q", "HEAD" };
    ProcResult r;
    if (git_simple(path, sym, ARRAY_COUNT(sym), &r)) {
        RpLine l = {};
        if (split_lines(r.out.data, r.out.count, &l, 1) && l.len) {
            out->head_ref = git_text_add(&out->text, l.s, l.len);
            const char* name = git_repo_str(out, out->head_ref);
            const u32 skip = strncmp(name, "refs/heads/", 11) == 0 ? 11 : 0;
            out->branch = git_text_add_str(&out->text, name + skip);
        }
    } else if (r.started && r.exit_code == 1) {
        out->detached = true;
    } else {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);

    char sha[80];
    if (!git_head_commit(path, sha, sizeof(sha), &out->unborn, err)) return false;
    out->head_sha = git_text_add_str(&out->text, sha);
    return true;
}

} // namespace

bool git_head_branch(const char* repo, char* out, u32 cap) {
    if (cap) out[0] = 0;
    // Not --short: with a tag of the same name it would say "heads/main".
    const char* args[] = { "symbolic-ref", "-q", "HEAD" };
    char full[1024];
    if (!git_out_line(repo, args, ARRAY_COUNT(args), full, sizeof(full), nullptr)) return false;
    const char* name = !strncmp(full, "refs/heads/", 11) ? full + 11 : full;
    if (!cap || strlen(name) >= cap) return false;
    strcpy_s(out, cap, name);
    return true;
}

bool git_head_commit(const char* repo, char* out, u32 cap, bool* unborn, Err* err) {
    *unborn = false;
    if (cap) out[0] = 0;
    const char* args[] = { "rev-parse", "-q", "--verify", "HEAD" };
    ProcResult r;
    const bool ok = git_simple(repo, args, ARRAY_COUNT(args), &r);
    if (ok) {
        RpLine l = {};
        if (split_lines(r.out.data, r.out.count, &l, 1) && l.len && l.len < cap) {
            memcpy(out, l.s, l.len);
            out[l.len] = 0;
        }
    } else if (r.started && !r.cancelled && !r.timed_out && r.exit_code == 1) {
        *unborn = true;     // -q --verify: exit 1 without a message
    } else {
        git_err(err, &r);
    }
    proc_result_free(&r);
    return ok || *unborn;
}

bool git_object_format(const char* repo, u8* out, Err* err) {
    *out = GIT_OBJECT_SHA1;
    char fmt[32];
    const char* args[] = { "rev-parse", "--show-object-format" };
    if (!git_out_line(repo, args, ARRAY_COUNT(args), fmt, sizeof(fmt), err)) return false;
    if (!strcmp(fmt, "sha256")) *out = GIT_OBJECT_SHA256;
    else if (strcmp(fmt, "sha1")) {
        err_set(err, "unknown object format '%s'", fmt);
        return false;
    }
    return true;
}

const char* git_empty_tree_id(u8 object_format) {
    return object_format == GIT_OBJECT_SHA256 ? "6ef19b41225c5369f1c104d45d8d85efa9b057b53b14b4b9b939dd74decc5321"
                                              : "4b825dc642cb6eb9a060e54bf8d69288fbee4904";
}

bool git_repo_open(const char* path, GitRepoInfo* out, Err* err) {
    *out = {};
    bool not_repo;
    if (!run_rev_parse(path, out, &not_repo, err) || !read_head(path, out, err)) {
        git_repo_info_free(out);
        return false;
    }
    return true;
}

void git_repo_info_free(GitRepoInfo* r) {
    vec_free(&r->text);
    *r = {};
}

bool git_repo_check(const char* path, u8* kind, GitRepoInfo* info, Err* err) {
    *info = {};
    *kind = GIT_PATH_MISSING;
    const u32 wcap = (u32)strlen(path) + 1;
    wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * wcap);
    if (!w) return false;
    const DWORD attr = wide_from_utf8(w, wcap, path) ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    if (attr == INVALID_FILE_ATTRIBUTES) return true;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        *kind = GIT_PATH_NOT_DIR;
        return true;
    }
    bool not_repo = false;
    Err local;
    if (!run_rev_parse(path, info, &not_repo, &local)) {
        git_repo_info_free(info);
        if (not_repo) {
            *kind = GIT_PATH_NOT_REPO;
            return true;
        }
        if (err) *err = local;
        return false;
    }
    if (!read_head(path, info, err)) {
        git_repo_info_free(info);
        return false;
    }
    if (info->bare) *kind = GIT_PATH_BARE;
    else if (info->inside_git_dir) *kind = GIT_PATH_GIT_DIR;
    else *kind = info->prefix ? GIT_PATH_REPO_SUBDIR : GIT_PATH_REPO_ROOT;
    return true;
}

bool git_init(const char* dir, const char* branch, Err* err) {
    if (!dir || !dir[0]) {
        err_set(err, "no directory given");
        return false;
    }
    const bool has_branch = branch && branch[0];
    if (has_branch && branch[0] == '-') {
        err_set(err, "invalid branch name '%s'", branch);
        return false;
    }
    const char* args[6] = { "init", "-q" };
    u32 n = 2;
    if (has_branch) {
        args[n++] = "-b";
        args[n++] = branch;
    }
    args[n++] = "--";
    args[n++] = dir;
    ProcResult r;
    const bool ok = git_simple(nullptr, args, n, &r);
    if (!ok) git_err(err, &r);
    proc_result_free(&r);
    return ok;
}

// ---- in-progress operation ----

namespace {

struct StateReader {
    const char* git_dir;
    Vec<char> buf;
    char path[4096];
};

bool state_path(StateReader* s, const char* rel) {
    const int n = snprintf(s->path, sizeof(s->path), "%s/%s", s->git_dir, rel);
    return n > 0 && (u32)n < sizeof(s->path);
}

bool state_exists(StateReader* s, const char* rel) {
    if (!state_path(s, rel)) return false;
    const u32 wcap = (u32)strlen(s->path) + 1;
    wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * wcap);
    if (!w) return false;
    const bool ok = wide_from_utf8(w, wcap, s->path) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
    free(w);
    return ok;
}

// First line of a state file, trimmed, control characters rejected. False when missing.
bool state_line(StateReader* s, const char* rel, const char** line, u32* len) {
    if (!state_path(s, rel) || !git_read_file(s->path, 4096, &s->buf)) return false;
    u32 b = 0, e = 0;
    while (b < s->buf.count && (s->buf.data[b] == ' ' || s->buf.data[b] == '\t')) ++b;
    e = b;
    while (e < s->buf.count && s->buf.data[e] != '\n' && s->buf.data[e] != '\r') ++e;
    while (e > b && (s->buf.data[e - 1] == ' ' || s->buf.data[e - 1] == '\t')) --e;
    for (u32 i = b; i < e; ++i)
        if ((u8)s->buf.data[i] < 0x20) return false;
    *line = s->buf.data + b;
    *len = e - b;
    return true;
}

bool is_hex_sha(const char* s, u32 len) {
    if (len != 40 && len != 64) return false;
    for (u32 i = 0; i < len; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

u32 state_sha(StateReader* s, GitRepoState* out, const char* rel) {
    const char* l;
    u32 len;
    if (!state_line(s, rel, &l, &len) || !is_hex_sha(l, len)) return 0;
    return git_text_add(&out->text, l, len);
}

u32 state_text(StateReader* s, GitRepoState* out, const char* rel) {
    const char* l;
    u32 len;
    return state_line(s, rel, &l, &len) ? git_text_add(&out->text, l, len) : 0;
}

u32 state_u32(StateReader* s, const char* rel) {
    const char* l;
    u32 len;
    if (!state_line(s, rel, &l, &len) || !len || len > 9) return 0;
    u32 v = 0;
    for (u32 i = 0; i < len; ++i) {
        if (l[i] < '0' || l[i] > '9') return 0;
        v = v * 10 + (u32)(l[i] - '0');
    }
    return v;
}

} // namespace

const char* git_repo_op_name(u8 op) {
    switch (op) {
    case GIT_OP_MERGE: return "merge";
    case GIT_OP_REBASE: return "rebase";
    case GIT_OP_AM: return "am";
    case GIT_OP_CHERRY_PICK: return "cherry-pick";
    case GIT_OP_REVERT: return "revert";
    default: return "none";
    }
}

bool git_repo_state_read(const char* git_dir, GitRepoState* out, Err* err) {
    *out = {};
    if (!git_dir || !git_dir[0]) {
        err_set(err, "no git dir");
        return false;
    }
    StateReader s = {};
    s.git_dir = git_dir;
    if (state_exists(&s, "rebase-merge")) {
        // (rebase-merge/interactive exists for plain `git rebase` too since the merge backend became the default)
        out->op = GIT_OP_REBASE;
        out->step = state_u32(&s, "rebase-merge/msgnum");
        out->total = state_u32(&s, "rebase-merge/end");
        out->onto = state_sha(&s, out, "rebase-merge/onto");
        out->orig_head = state_sha(&s, out, "rebase-merge/orig-head");
        out->head_name = state_text(&s, out, "rebase-merge/head-name");
        out->head = state_sha(&s, out, "REBASE_HEAD");
    } else if (state_exists(&s, "rebase-apply")) {
        out->op = state_exists(&s, "rebase-apply/applying") ? GIT_OP_AM : GIT_OP_REBASE;
        out->step = state_u32(&s, "rebase-apply/next");
        out->total = state_u32(&s, "rebase-apply/last");
        if (out->op == GIT_OP_REBASE) {
            out->onto = state_sha(&s, out, "rebase-apply/onto");
            out->orig_head = state_sha(&s, out, "rebase-apply/orig-head");
            out->head_name = state_text(&s, out, "rebase-apply/head-name");
            out->head = state_sha(&s, out, "REBASE_HEAD");
        }
    } else if (state_exists(&s, "MERGE_HEAD")) {
        out->op = GIT_OP_MERGE;
        out->head = state_sha(&s, out, "MERGE_HEAD");
    } else if (state_exists(&s, "CHERRY_PICK_HEAD")) {
        out->op = GIT_OP_CHERRY_PICK;
        out->head = state_sha(&s, out, "CHERRY_PICK_HEAD");
    } else if (state_exists(&s, "REVERT_HEAD")) {
        out->op = GIT_OP_REVERT;
        out->head = state_sha(&s, out, "REVERT_HEAD");
    }
    if (out->head_name && !strcmp(git_state_str(out, out->head_name), "detached HEAD")) out->head_name = 0;
    if (out->op == GIT_OP_MERGE || out->op == GIT_OP_CHERRY_PICK || out->op == GIT_OP_REVERT) {
        if (state_path(&s, "MERGE_MSG") && git_read_file(s.path, 1u << 20, &s.buf) && s.buf.count)
            out->message = git_text_add(&out->text, s.buf.data, (u32)strnlen(s.buf.data, s.buf.count));
    }
    out->sequencer = state_exists(&s, "sequencer");
    if (state_exists(&s, "BISECT_START")) {
        out->bisecting = true;
        out->bisect_start = state_text(&s, out, "BISECT_START");
    }
    vec_free(&s.buf);
    return true;
}

bool git_repo_state(const char* repo, GitRepoState* out, Err* err) {
    *out = {};
    const char* args[] = { "rev-parse", "--absolute-git-dir" };
    char dir[4096];
    return git_out_line(repo, args, ARRAY_COUNT(args), dir, sizeof(dir), err) && git_repo_state_read(dir, out, err);
}

void git_repo_state_free(GitRepoState* s) {
    vec_free(&s->text);
    *s = {};
}
