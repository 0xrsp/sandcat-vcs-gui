#include "app/conflicts_logic.h"
#include "git/commit.h"
#include <stdio.h>
#include <string.h>

static const char* short_sha(const char* sha, char* buf, u32 cap) {
    snprintf(buf, cap, "%.7s", sha ? sha : "");
    return buf;
}

// A branch whose tip is `sha`: local branches first, then remote ones.
static const char* branch_at(const GitRefs* refs, const char* sha) {
    if (!refs || !sha || !sha[0]) return nullptr;
    for (int pass = 0; pass < 2; ++pass)
        for (u32 i = 0; i < refs->branches.count; ++i) {
            const GitBranch& b = refs->branches.data[i];
            if (b.remote_branch == (pass == 1) && !strcmp(git_refs_str(refs, b.sha), sha)) return git_refs_str(refs, b.name);
        }
    return nullptr;
}

// The first '...' quoted name on the first line of a merge message ("Merge branch 'feature' into main").
static bool quoted_name(const char* msg, char* out, u32 cap) {
    if (!msg) return false;
    const char* eol = strchr(msg, '\n');
    if (!eol) eol = msg + strlen(msg);
    const char* a = (const char*)memchr(msg, '\'', (size_t)(eol - msg));
    if (!a) return false;
    const char* b = (const char*)memchr(a + 1, '\'', (size_t)(eol - a - 1));
    if (!b || b == a + 1) return false;
    snprintf(out, cap, "%.*s", (int)(b - a - 1), a + 1);
    return true;
}

void conflict_names(const GitRepoState* st, const GitStatus* status, const GitRefs* refs, ConflictNames* out) {
    *out = {};
    char sh[16];
    const char* branch = status ? git_status_str(status, status->branch_head) : "";
    char cur[256];
    if (branch[0]) snprintf(cur, sizeof(cur), "%s", branch);
    else if (status && status->branch_oid) snprintf(cur, sizeof(cur), "commit %s", short_sha(git_status_str(status, status->branch_oid), sh, sizeof(sh)));
    else snprintf(cur, sizeof(cur), "HEAD");
    const char* head = st ? git_state_str(st, st->head) : "";
    snprintf(out->ours, sizeof(out->ours), "%s", cur);
    switch (st ? st->op : (u8)GIT_OP_NONE) {
        case GIT_OP_MERGE: {
            if (quoted_name(git_state_str(st, st->message), out->theirs, sizeof(out->theirs))) break;
            const char* b = branch_at(refs, head);
            if (b) snprintf(out->theirs, sizeof(out->theirs), "%s", b);
            else snprintf(out->theirs, sizeof(out->theirs), "commit %s", short_sha(head, sh, sizeof(sh)));
            break;
        }
        case GIT_OP_REBASE: {
            const char* onto = git_state_str(st, st->onto);
            const char* b = branch_at(refs, onto);
            if (b) snprintf(out->ours, sizeof(out->ours), "%s", b);
            else snprintf(out->ours, sizeof(out->ours), "commit %s", short_sha(onto, sh, sizeof(sh)));
            const char* hn = git_state_str(st, st->head_name);
            if (!strncmp(hn, "refs/heads/", 11)) hn += 11;
            if (hn[0]) snprintf(out->theirs, sizeof(out->theirs), "%s", hn);
            else snprintf(out->theirs, sizeof(out->theirs), "commit %s", short_sha(head[0] ? head : git_state_str(st, st->orig_head), sh, sizeof(sh)));
            break;
        }
        case GIT_OP_CHERRY_PICK: snprintf(out->theirs, sizeof(out->theirs), "commit %s", short_sha(head, sh, sizeof(sh))); break;
        case GIT_OP_REVERT: snprintf(out->theirs, sizeof(out->theirs), "the revert of %s", short_sha(head, sh, sizeof(sh))); break;
        case GIT_OP_AM: snprintf(out->theirs, sizeof(out->theirs), "the patch"); break;
        default: snprintf(out->theirs, sizeof(out->theirs), "the stash"); break;
    }
}

void conflict_merge_message(const char* merge_msg, char* out, u32 cap) {
    if (!cap) return;
    u32 n = 0;
    const char* s = merge_msg ? merge_msg : "";
    while (*s) {
        const char* e = strchr(s, '\n');
        const char* next = e ? e + 1 : s + strlen(s);
        if (!e) e = next;
        if (*s != '#') {
            const u32 len = (u32)(e - s);
            if (n + len + 2 > cap) break;
            memcpy(out + n, s, len);
            n += len;
            out[n++] = '\n';
        }
        s = next;
    }
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) --n;
    out[n] = 0;
}

u8 conflict_seq_op(u8 repo_op) {
    switch (repo_op) {
        case GIT_OP_MERGE: return GSEQ_MERGE;
        case GIT_OP_REBASE: return GSEQ_REBASE;
        case GIT_OP_CHERRY_PICK: return GSEQ_CHERRY_PICK;
        case GIT_OP_REVERT: return GSEQ_REVERT;
        case GIT_OP_AM: return GSEQ_AM;
        default: return GSEQ_NONE;
    }
}

const char* conflict_op_verb(u8 repo_op) {
    switch (repo_op) {
        case GIT_OP_MERGE: return "merge";
        case GIT_OP_REBASE: return "rebase";
        case GIT_OP_CHERRY_PICK: return "cherry-pick";
        case GIT_OP_REVERT: return "revert";
        case GIT_OP_AM: return "patch";
        default: return "";
    }
}

void conflict_markers_run(const char* repo, const char* const* paths, u32 count, u32* out) {
    for (u32 i = 0; i < count; ++i) {
        u32 n = 0;
        Err e = {};
        out[i] = git_conflict_markers(repo, paths[i], 0, &n, &e) ? n : ~0u;
    }
}

void conflict_req_add_path(ConflictReq* r, const char* path) {
    const u32 n = (u32)strlen(path) + 1;
    if (!vec_reserve(&r->paths, r->paths.count + n)) return;
    memcpy(r->paths.data + r->paths.count, path, n);
    r->paths.count += n;
    ++r->path_count;
}

void conflict_req_free(ConflictReq* r) {
    if (r) vec_free(&r->paths);
}

bool conflict_run(const ConflictReq* r, GitOpResult* out, Err* err) {
    *out = {};
    Vec<const char*> paths = {};
    for (u32 off = 0, i = 0; i < r->path_count && off < r->paths.count; ++i) {
        vec_push(&paths, (const char*)r->paths.data + off);
        off += (u32)strnlen(r->paths.data + off, r->paths.count - off) + 1;
    }
    bool ok = true;
    const u8 seq = conflict_seq_op(r->op);
    switch (r->action) {
        case CONFLICT_TAKE_OURS:
        case CONFLICT_TAKE_THEIRS:
            for (u32 i = 0; ok && i < paths.count; ++i)
                ok = git_conflict_take(r->repo, paths.data[i], r->action == CONFLICT_TAKE_OURS ? GCS_OURS : GCS_THEIRS, err);
            break;
        case CONFLICT_MARK_RESOLVED: ok = git_conflict_mark_resolved(r->repo, paths.data, paths.count, err); break;
        case CONFLICT_CONTINUE:
            if (paths.count) ok = git_conflict_mark_resolved(r->repo, paths.data, paths.count, err);
            if (ok && seq == GSEQ_NONE) {
                err_set(err, "There is no operation to continue.");
                ok = false;
            } else if (ok && seq == GSEQ_MERGE && r->message[0]) {
                if (git_has_unmerged(r->repo)) {
                    err_set(err, "Some files still have conflicts. Resolve them first.");
                    out->fail = GF_UNMERGED;
                    ok = false;
                } else {
                    GitCommitOpts o = {};
                    o.message = r->message;
                    GitCommitResult res = {};
                    ok = git_commit_create(r->repo, &o, &res, err);
                    out->outcome = GO_DONE;
                }
            } else if (ok) {
                ok = git_seq_continue(r->repo, seq, out, err);
            }
            break;
        case CONFLICT_ABORT:
        case CONFLICT_SKIP:
            if (seq == GSEQ_NONE || (r->action == CONFLICT_SKIP && seq == GSEQ_MERGE)) {
                err_set(err, "There is no operation to %s.", r->action == CONFLICT_ABORT ? "abort" : "skip");
                ok = false;
            } else {
                ok = r->action == CONFLICT_ABORT ? git_seq_abort(r->repo, seq, out, err) : git_seq_skip(r->repo, seq, out, err);
            }
            break;
        default: err_set(err, "unknown action"); ok = false; break;
    }
    vec_free(&paths);
    return ok;
}
