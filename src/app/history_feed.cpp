// Paged commit feeds of the History / compare lists, loaded on read tasks (app/history.h).
#include "app/history.h"
#include "app/tasks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
struct HistFeedReq {
    HistFeed* feed;             // static storage of a view (outlives every task)
    u32 token;
    bool reload;
    char repo[1024];
    char rev[200];
    char query[256];
    u32 skip, count;
    char* frontier;             // continue after the list from here (a copy of HistList.frontier); null: skip
    u32 frontier_len;
};
}  // namespace

static void feed_work(TaskCtx* t) {
    HistFeedReq* r = (HistFeedReq*)t->user;
    GitLog* page = (GitLog*)calloc(1, sizeof(GitLog));
    if (!page) return;
    t->payload = page;
    if (r->query[0]) t->ok = git_log_search(r->repo, r->rev, r->query, 1000, page, &t->err);
    else if (r->frontier) t->ok = hist_load_after(r->repo, r->rev, r->frontier, r->frontier_len, r->count, &t->cancel, page, &t->err);
    else t->ok = hist_load_page(r->repo, r->rev, r->skip, r->count, &t->cancel, page, &t->err);
}

static void feed_done(TaskCtx* t) {
    HistFeedReq* r = (HistFeedReq*)t->user;
    GitLog* page = (GitLog*)t->payload;
    HistFeed* f = r->feed;
    if (f->token == r->token) {
        f->loading = false;
        if (!t->ok || !page) {
            if (!task_was_cancelled(t)) snprintf(f->error, sizeof(f->error), "%s", t->err.msg[0] ? t->err.msg : "out of memory");
            if (r->reload) {        // the old list is of something else now: drop it
                hist_list_free(&f->list);
                f->loaded = true;
                f->list.complete = true;
            }
        } else {
            f->error[0] = 0;
            if (r->reload) {
                f->old_first[0] = 0;
                if (hist_list_count(&f->list)) snprintf(f->old_first, sizeof(f->old_first), "%s", hist_list_sha(&f->list, 0));
                hist_list_free(&f->list);
                f->adopted = true;
            }
            // A search is one complete result (git_log_search sorts and caps it).
            hist_list_append(&f->list, page, r->query[0] ? page->commits.count + 1 : r->count);
            f->loaded = true;
        }
        f->reloading = false;
    }
    if (page) {
        git_log_free(page);
        free(page);
    }
    free(r->frontier);
    free(r);
}

static void start(HistFeed* f, bool reload, u32 skip, u32 count) {
    HistFeedReq* r = (HistFeedReq*)calloc(1, sizeof(HistFeedReq));
    if (!r) return;
    const HistList* l = &f->list;
    if (skip && !f->query[0] && !l->frontier_lost && l->frontier_count && hist_can_continue(f->rev)) {
        r->frontier = (char*)malloc(l->frontier.count);
        if (r->frontier) {
            memcpy(r->frontier, l->frontier.data, l->frontier.count);
            r->frontier_len = l->frontier.count;
        }
    }
    r->feed = f;
    r->token = ++f->token;
    r->reload = reload;
    snprintf(r->repo, sizeof(r->repo), "%s", f->repo);
    snprintf(r->rev, sizeof(r->rev), "%s", f->rev);
    snprintf(r->query, sizeof(r->query), "%s", f->query);
    r->skip = skip;
    r->count = count;
    const TaskDesc d = { f->query[0] ? "Searching history" : "Loading history", f->repo, TASK_READ, feed_work, feed_done, r };
    if (task_start(&d)) {
        f->loading = true;
        f->reloading = reload;
    } else {
        free(r->frontier);
        free(r);
    }
}

void feed_load(HistFeed* f, const char* repo, const char* rev, u32 want) {
    snprintf(f->repo, sizeof(f->repo), "%s", repo);
    snprintf(f->rev, sizeof(f->rev), "%s", rev);
    f->query[0] = 0;
    f->error[0] = 0;
    // Whole pages, so later pages continue with the usual sizes.
    u32 n = HIST_FIRST_PAGE;
    while (n < want && n < 20000) n += hist_page_size(n);
    start(f, true, 0, n);
}

void feed_search(HistFeed* f, const char* repo, const char* rev, const char* query) {
    snprintf(f->repo, sizeof(f->repo), "%s", repo);
    snprintf(f->rev, sizeof(f->rev), "%s", rev);
    snprintf(f->query, sizeof(f->query), "%s", query);
    f->error[0] = 0;
    start(f, true, 0, 0);
}

void feed_more(HistFeed* f) {
    if (f->loading || !f->loaded || f->list.complete || f->query[0] || f->error[0]) return;
    if (!f->list.frontier_count && !f->list.frontier_lost) {     // every parent is listed: the walk is done
        f->list.complete = true;
        return;
    }
    const u32 n = hist_list_count(&f->list);
    start(f, false, n, hist_page_size(n));
}

void feed_reset(HistFeed* f) {
    ++f->token;
    hist_list_free(&f->list);
    f->repo[0] = f->rev[0] = f->query[0] = f->error[0] = f->old_first[0] = 0;
    f->loading = f->reloading = f->loaded = f->adopted = false;
}

bool feed_is(const HistFeed* f, const char* repo, const char* rev, const char* query) {
    return !strcmp(f->repo, repo) && !strcmp(f->rev, rev) && !strcmp(f->query, query ? query : "");
}
