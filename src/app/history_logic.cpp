#include "app/history_logic.h"
#include "core/hashkey.h"
#include "git/branch.h"
#include "git/merge.h"
#include "git/stash.h"
#include "git/tag.h"
#include <stdio.h>
#include <string.h>

// ---- paged commit list -----------------------------------------------------------------------------------------

u32 hist_page_size(u32 loaded) {
    if (loaded < HIST_FIRST_PAGE) return HIST_FIRST_PAGE;
    const u32 n = loaded / 2;
    return n < 1000 ? 1000 : n > HIST_MAX_PAGE ? HIST_MAX_PAGE : n;
}

void hist_list_free(HistList* l) {
    for (u32 i = 0; i < l->pages.count; ++i) git_log_free(&l->pages.data[i]);
    vec_free(&l->pages);
    vec_free(&l->rows);
    hm_free(&l->by_sha);
    vec_free(&l->frontier);
    *l = {};
}

const GitLog* hist_list_log(const HistList* l, u32 row) {
    return row < l->rows.count ? &l->pages.data[l->rows.data[row].page] : nullptr;
}

const GitCommit* hist_list_commit(const HistList* l, u32 row) {
    if (row >= l->rows.count) return nullptr;
    const HistRow& r = l->rows.data[row];
    return &l->pages.data[r.page].commits.data[r.index];
}

const char* hist_list_sha(const HistList* l, u32 row) {
    const GitCommit* c = hist_list_commit(l, row);
    return c ? git_log_str(hist_list_log(l, row), c->sha) : "";
}

i32 hist_list_find(const HistList* l, const char* sha) {
    u32 row;
    if (!sha || !sha[0] || !hm_get(&l->by_sha, key64_str(sha), &row) || row >= l->rows.count) return -1;
    return strcmp(hist_list_sha(l, row), sha) == 0 ? (i32)row : -1;
}

void hist_list_append(HistList* l, GitLog* page, u32 requested) {
    const u32 got = page->commits.count;
    if ((got < requested && !page->truncated) || !got) l->complete = true;     // truncated: stopped at the byte cap
    if (!got || !vec_push(&l->pages, *page)) {
        git_log_free(page);
        *page = {};
        return;
    }
    *page = {};
    const u32 pi = l->pages.count - 1;
    const GitLog* p = &l->pages.data[pi];
    const u32 first_row = l->rows.count;
    vec_reserve(&l->rows, l->rows.count + got);
    for (u32 i = 0; i < got; ++i) {
        const char* sha = git_log_str(p, p->commits.data[i].sha);
        if (hist_list_find(l, sha) >= 0) continue;
        if (!vec_push(&l->rows, HistRow{ pi, i })) break;
        hm_put(&l->by_sha, key64_str(sha), l->rows.count - 1);
    }
    // New frontier: the old one minus what got listed, plus the unlisted parents of the new rows (unique).
    Vec<char> nf = {};
    u32 n = 0;
    HashMap seen = {};
    auto add = [&](const char* sha, u32 len) {
        char buf[80];
        if (!len || len >= sizeof(buf)) return;
        memcpy(buf, sha, len);
        buf[len] = 0;
        const u64 h = key64(buf, len);
        u32 dummy;
        if (hist_list_find(l, buf) >= 0 || hm_get(&seen, h, &dummy)) return;
        if (!vec_reserve(&nf, nf.count + len + 2)) {
            l->frontier_lost = true;
            return;
        }
        memcpy(nf.data + nf.count, buf, len);
        nf.count += len;
        nf.data[nf.count++] = '\n';
        hm_put(&seen, h, n++);
    };
    for (u32 i = 0; i < l->frontier.count;) {
        u32 e = i;
        while (e < l->frontier.count && l->frontier.data[e] != '\n') ++e;
        add(l->frontier.data + i, e - i);
        i = e + 1;
    }
    for (u32 r = first_row; r < l->rows.count; ++r) {
        const GitCommit* c = hist_list_commit(l, r);
        for (u32 k = 0; k < c->parent_count; ++k) {
            const char* ps = git_commit_parent(p, c, k);
            add(ps, (u32)strlen(ps));
        }
    }
    hm_free(&seen);
    vec_free(&l->frontier);
    l->frontier = nf;
    l->frontier_count = n;
}

void hist_sha_set_build(HistShaSet* s, const GitStrList* list) {
    hm_clear(&s->map);
    s->list = list;
    for (u32 i = 0; list && i < list->items.count; ++i) hm_put(&s->map, key64_str(git_str_list_get(list, i)), i);
}

bool hist_sha_set_has(const HistShaSet* s, const char* sha) {
    u32 i;
    return s->list && sha && sha[0] && hm_get(&s->map, key64_str(sha), &i) && !strcmp(git_str_list_get(s->list, i), sha);
}

void hist_sha_set_free(HistShaSet* s) {
    hm_free(&s->map);
    s->list = nullptr;
}

bool hist_load_page(const char* repo, const char* rev, u32 skip, u32 count, std::atomic<bool>* cancel, GitLog* out, Err* err) {
    if (!rev || !rev[0] || rev[0] == '-') {
        *out = {};
        err_set(err, "invalid revision '%s'", rev ? rev : "");
        return false;
    }
    GitLogOpts o;
    o.rev = rev;
    o.skip = skip;
    o.max_count = count;
    o.cancel = cancel;
    return git_log(repo, &o, out, err);
}

bool hist_can_continue(const char* rev) { return rev && rev[0] && rev[0] != '-' && !strstr(rev, "..."); }

bool hist_load_after(const char* repo, const char* rev, const char* frontier, u32 frontier_len, u32 count,
                     std::atomic<bool>* cancel, GitLog* out, Err* err) {
    *out = {};
    if (!hist_can_continue(rev) || !diff_rev_ok(rev)) {
        err_set(err, "invalid revision '%s'", rev ? rev : "");
        return false;
    }
    if (!frontier || !frontier_len) {
        err_set(err, "nothing more to load");
        return false;
    }
    // "left..right": the walk excludes what `left` reaches, as the first page did.
    const char* dots = strstr(rev, "..");
    const u32 left_len = dots ? (u32)(dots - rev) : 0;
    if (dots && (!left_len || rev[0] == '^')) {
        err_set(err, "invalid revision '%s'", rev);
        return false;
    }
    Vec<char> in = {};
    if (!vec_reserve(&in, frontier_len + left_len + 4)) {
        err_set(err, "out of memory");
        return false;
    }
    memcpy(in.data, frontier, frontier_len);
    in.count = frontier_len;
    if (in.data[in.count - 1] != '\n') in.data[in.count++] = '\n';
    if (left_len) {
        in.data[in.count++] = '^';
        memcpy(in.data + in.count, rev, left_len);
        in.count += left_len;
        in.data[in.count++] = '\n';
    }
    GitLogOpts o;
    o.stdin_revs = in.data;
    o.stdin_len = in.count;
    o.max_count = count;
    o.cancel = cancel;
    const bool ok = git_log(repo, &o, out, err);
    vec_free(&in);
    return ok;
}

// ---- details -------------------------------------------------------------------------------------------------------

void hist_detail_free(HistDetail* d) {
    git_commit_detail_free(&d->d);
    vec_free(&d->untracked);
    *d = {};
}

bool hist_load_commit(const char* repo, const char* sha, HistDetail* out, Err* err) {
    *out = {};
    if (!diff_rev_ok(sha)) {
        err_set(err, "invalid commit '%s'", sha ? sha : "");
        return false;
    }
    if (!git_commit_detail(repo, sha, &out->d, err)) return false;
    const GitCommit* c = &out->d.log.commits.data[0];
    snprintf(out->sha, sizeof(out->sha), "%s", git_log_str(&out->d.log, c->sha));
    snprintf(out->parent, sizeof(out->parent), "%s", git_commit_parent(&out->d.log, c, 0));
    for (u32 i = 0; i < out->d.files.count; ++i) {
        out->added += out->d.files.data[i].added;
        out->removed += out->d.files.data[i].removed;
    }
    return true;
}

bool hist_load_stash(const char* repo, u32 index, const char* expect_sha, HistDetail* out, Err* err) {
    *out = {};
    out->stash = true;
    out->stash_index = index;
    GitStashFiles sf = {};
    if (!git_stash_files(repo, index, &sf, err)) {
        git_stash_files_free(&sf);
        return false;
    }
    if (expect_sha && expect_sha[0] && strcmp(expect_sha, sf.sha) != 0) {
        git_stash_files_free(&sf);
        err_set(err, "The stash list changed: stash@{%u} is another entry now.", index);
        return false;
    }
    snprintf(out->sha, sizeof(out->sha), "%s", sf.sha);
    snprintf(out->untracked_sha, sizeof(out->untracked_sha), "%s", sf.untracked_sha);
    GitLogOpts o;
    o.rev = out->sha;
    o.max_count = 1;
    o.full_message = true;
    if (!git_log(repo, &o, &out->d.log, err) || out->d.log.commits.count != 1) {
        if (!err || !err->msg[0]) err_set(err, "stash@{%u} not found", index);
        git_stash_files_free(&sf);
        return false;
    }
    const GitCommit* c = &out->d.log.commits.data[0];
    snprintf(out->parent, sizeof(out->parent), "%s", git_commit_parent(&out->d.log, c, 0));
    for (u32 i = 0; i < sf.files.count; ++i) {
        const GitStashFile& f = sf.files.data[i];
        GitCommitFile cf = {};
        cf.status = f.status;
        cf.path = git_text_add_str(&out->d.log.text, git_stash_files_str(&sf, f.path));
        cf.old_path = f.old_path == f.path ? cf.path : git_text_add_str(&out->d.log.text, git_stash_files_str(&sf, f.old_path));
        if (!vec_push(&out->d.files, cf) || !vec_push(&out->untracked, (u8)f.untracked)) break;
    }
    git_stash_files_free(&sf);
    return true;
}

bool hist_file_ref(const HistDetail* d, u32 file, HistFileRef* out) {
    *out = {};
    if (file >= d->d.files.count) return false;
    const GitCommitFile& f = d->d.files.data[file];
    const char* path = git_detail_str(&d->d, f.path);
    const char* old_path = git_detail_str(&d->d, f.old_path);
    out->stash = d->stash;
    out->untracked = d->stash && file < d->untracked.count && d->untracked.data[file];
    snprintf(out->sha, sizeof(out->sha), "%s", d->sha);
    snprintf(out->untracked_sha, sizeof(out->untracked_sha), "%s", d->untracked_sha);
    snprintf(out->path, sizeof(out->path), "%s", path);
    if (old_path[0] && strcmp(old_path, path) != 0) snprintf(out->old_path, sizeof(out->old_path), "%s", old_path);
    return true;
}

bool hist_load_file_diff(const char* repo, const HistFileRef* f, const DiffOpts* opts, DiffFile* out, Err* err) {
    *out = {};
    const char* old_arg = f->old_path[0] ? f->old_path : nullptr;
    if (!f->stash) return git_diff_commit(repo, f->sha, f->path, old_arg, opts, out, err);
    if (f->untracked) return git_diff_revs(repo, nullptr, f->untracked_sha, f->path, nullptr, opts, out, err);
    char base[80];
    snprintf(base, sizeof(base), "%s^1", f->sha);
    return git_diff_revs(repo, base, f->sha, f->path, old_arg, opts, out, err);
}

u8 hist_badge_of(char status) {
    switch (status) {
        case 'A': return DFS_ADDED;
        case 'D': return DFS_DELETED;
        case 'R': return DFS_RENAMED;
        case 'C': return DFS_COPIED;
        case 'T': return DFS_TYPECHANGE;
        case 'U': return DFS_CONFLICTED;
        default: return DFS_MODIFIED;
    }
}

// ---- operations ------------------------------------------------------------------------------------------------------

static const char* const OP_LABELS[HOP_COUNT] = {
    "Reverting commit", "Creating branch", "Creating tag", "Deleting tag", "Cherry-picking commit",
    "Resetting to commit", "Checking out commit", "Merging", "Squash merging", "Rebasing",
};
static const char* const OP_FAIL[HOP_COUNT] = {
    "Revert failed", "Creating the branch failed", "Creating the tag failed", "Deleting the tag failed",
    "Cherry-pick failed", "Reset failed", "Checking out the commit failed", "Merge failed", "Squash merge failed",
    "Rebase failed",
};
const char* hist_op_label(u8 kind) { return kind < HOP_COUNT ? OP_LABELS[kind] : "Working"; }
const char* hist_op_fail_title(u8 kind) { return kind < HOP_COUNT ? OP_FAIL[kind] : "Operation failed"; }

bool hist_op_run(const char* repo, const HistOp* op, GitOpResult* res, Err* err) {
    *res = {};
    const char* sha = op->sha;
    switch (op->kind) {
        case HOP_REVERT: return git_revert(repo, sha, res, err);
        case HOP_CREATE_BRANCH: return git_branch_create(repo, op->name, sha, op->checkout, res, err);
        case HOP_CREATE_TAG: {
            GitTagOpts t = {};
            t.name = op->name;
            t.rev = sha;
            t.message = op->message[0] ? op->message : nullptr;
            return git_tag_create(repo, &t, res, err);
        }
        case HOP_DELETE_TAG: return git_tag_delete(repo, op->name, res, err);
        case HOP_CHERRY_PICK: {
            if (strcmp(op->name, op->current) != 0) {
                GitSwitchOpts s = {};
                s.target = op->name;
                s.kind = GSW_BRANCH;
                s.dirty = GDM_REFUSE;
                if (!git_switch(repo, &s, res, err)) return false;
            }
            return git_cherry_pick(repo, &sha, 1, false, res, err);
        }
        case HOP_RESET:
            if (!git_reset(repo, op->reset_mode, sha, err)) {
                res->fail = GF_ERROR;
                return false;
            }
            res->outcome = GO_DONE;
            return true;
        case HOP_CHECKOUT: {
            GitSwitchOpts s = {};
            s.target = sha;
            s.kind = GSW_DETACH;
            s.dirty = GDM_BRING;
            return git_switch(repo, &s, res, err);
        }
        case HOP_MERGE: return git_merge(repo, op->name, res, err);
        case HOP_SQUASH: return git_merge_squash(repo, op->name, res, err);
        case HOP_REBASE: return git_rebase(repo, op->name, res, err);
        default: break;
    }
    err_set(err, "unknown operation");
    res->fail = GF_ERROR;
    return false;
}

void hist_sanitize_ref_name(const char* in, char* out, u32 cap) {
    if (!cap) return;
    u32 n = 0;
    auto bad = [](u8 c) {
        return c <= ' ' || c == 0x7f || c == '~' || c == '^' || c == ':' || c == '?' || c == '*' || c == '[' || c == '\\';
    };
    for (const u8* p = (const u8*)in; *p && n + 1 < cap; ++p) {
        u8 c = bad(*p) ? (u8)'-' : *p;
        if (c == '.' && n && out[n - 1] == '.') continue;                       // ".."
        if (c == '/' && (n == 0 || out[n - 1] == '/')) continue;                // leading / double slash
        if (c == '{' && n && out[n - 1] == '@') c = '-';                        // "@{"
        if ((c == '-' || c == '.') && (n == 0 || out[n - 1] == '/')) continue;   // a component starting with - or .
        if (c == '-' && out[n - 1] == '-') continue;                            // runs of '-'
        out[n++] = (char)c;
    }
    for (;;) {      // trailing '/', '.', '-', ".lock"
        if (n >= 5 && !memcmp(out + n - 5, ".lock", 5)) { n -= 5; continue; }
        if (n && (out[n - 1] == '/' || out[n - 1] == '.' || out[n - 1] == '-')) { --n; continue; }
        break;
    }
    out[n] = 0;
    if (n == 1 && out[0] == '@') out[0] = 0;
}
