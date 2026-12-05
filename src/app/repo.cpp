#include "app/repo.h"
#include "app/repo_logic.h"
#include "app/settings.h"
#include "app/tasks.h"
#include "app/toolbar_logic.h"
#include "zc/str.h"
#include "zc/timer.h"
#include "gh/gh.h"
#include "git/log.h"
#include <windows.h>
#include <atomic>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- state ----------------------------------------------------------------------------------------------------

static HWND s_hwnd;
static u32 s_session;                   // bumped on every repository switch: older results are dropped
static char s_path[1024];
static u8 s_state = REPO_NONE;
static char s_error[1024];
static GitRepoInfo s_info;
static bool s_has_info;
static RepoSnap* s_snap;
static u32 s_gen;
static RepoRefreshGate s_gate;
static u32 s_task;                      // the open / refresh task in flight (0 = none)

static GhAuthStatus s_auth;
static bool s_has_auth, s_auth_loading;
static f64 s_auth_time = -1000.0;

namespace {
struct RepoGhCacheEntry {
    char path[1024];
    char origin[1024];          // the remote URL `gh` was derived from (a changed origin loads again)
    RepoGitHub gh;
};
}  // namespace
static RepoGhCacheEntry s_gh_cache[16];
static u32 s_gh_next;
static RepoGitHub s_gh_none;

// ---- snapshot ---------------------------------------------------------------------------------------------------

namespace {
struct RepoSnapTaskReq {
    u32 session;
    bool open;                      // open the repository first (git_repo_open)
    u32 parts;                      // RepoPart bits to run (open: all)
    RepoSnap* snap;                 // the parts not run already copied in (UI thread), owned until adopted
    char path[1024];
    char git_dir[1024];
};
struct RepoSnapResult {
    u8 state;                       // REPO_READY / REPO_MISSING / REPO_ERROR
    bool has_info;
    GitRepoInfo info;
    RepoSnap* snap;
};
}  // namespace

static void snapshot_work(TaskCtx* t) {
    RepoSnapTaskReq* r = (RepoSnapTaskReq*)t->user;
    RepoSnapResult* res = (RepoSnapResult*)calloc(1, sizeof(RepoSnapResult));
    if (!res) return;
    t->payload = res;
    if (r->open) {
        wchar_t w[1100];
        const DWORD attr = wide_from_utf8(w, ARRAY_COUNT(w), r->path) ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            res->state = REPO_MISSING;
            err_set(&t->err, "The folder %s can't be found. It may have been moved, renamed or deleted.", r->path);
            return;
        }
    }
    RepoSnap* s = r->snap;
    r->snap = nullptr;
    if (!s) return;
    RepoSnapReq q = {};
    q.repo = r->path;
    q.git_dir = r->git_dir;
    q.parts = r->parts;
    q.threads = REPO_SNAP_THREADS;
    q.cancel = &t->cancel;
    q.open = r->open ? &res->info : nullptr;        // opened alongside the snapshot's calls
    const bool built = repo_snap_build(&q, s, &t->err);
    res->has_info = r->open && res->info.text.count;
    if (res->has_info && res->info.bare) {
        repo_snap_free(s);
        res->state = REPO_ERROR;
        err_set(&t->err, "%s is a bare repository (no working tree).", r->path);
        return;
    }
    if (!built) {
        repo_snap_free(s);
        res->state = REPO_ERROR;
        return;
    }
    res->snap = s;
    res->state = REPO_READY;
    t->ok = true;
}

static void watcher_start(const GitRepoInfo* info);
static void watcher_stop();
static void watcher_set_ignore(const RepoIgnoreSet* set);
static void ensure_github(bool force);
static void start_snapshot(bool open, u32 parts);
static void wake_poll();

static void snapshot_done(TaskCtx* t) {
    RepoSnapTaskReq* r = (RepoSnapTaskReq*)t->user;
    RepoSnapResult* res = (RepoSnapResult*)t->payload;
    const bool current = r->session == s_session;
    if (current) s_task = 0;
    if (current && res && !task_was_cancelled(t)) {
        if (r->open) {
            if (res->has_info) {
                git_repo_info_free(&s_info);
                s_info = res->info;
                res->info = {};
                s_has_info = true;
            }
            s_state = res->state;
            snprintf(s_error, sizeof(s_error), "%s", t->err.msg);
        }
        if (res->snap) {
            RepoSnap* old = s_snap;
            s_snap = res->snap;
            s_snap->gen = ++s_gen;
            res->snap = nullptr;
            s_state = REPO_READY;
            s_error[0] = 0;
            if (r->open) watcher_start(&s_info);
            watcher_set_ignore(&s_snap->ignore);       // before `old` (the watcher may use its set) is freed
            repo_snap_free(old);
            ensure_github(false);       // also notices a new / changed origin
        } else if (!r->open) {
            // A failed refresh keeps the last good snapshot; the message shows in the Changes banner strip.
            snprintf(s_error, sizeof(s_error), "%s", t->err.msg);
        }
    }
    if (res) {
        git_repo_info_free(&res->info);
        repo_snap_free(res->snap);
        free(res);
    }
    repo_snap_free(r->snap);        // never started (cancelled while queued)
    free(r);
    u32 parts = 0;
    if (current && repo_gate_done(&s_gate, &parts)) start_snapshot(false, parts);
}

// open, or no snapshot yet: every part; else only `parts`, the rest copied from the current snapshot here (the worker
// never reads s_snap, which may be replaced or freed while it runs).
static void start_snapshot(bool open, u32 parts) {
    RepoSnapTaskReq* r = (RepoSnapTaskReq*)calloc(1, sizeof(RepoSnapTaskReq));
    RepoSnap* s = repo_snap_new();
    if (!r || !s) {
        free(r);
        repo_snap_free(s);
        repo_gate_reset(&s_gate);
        return;
    }
    parts &= RP_ALL;
    if (open || !s_snap) parts = RP_ALL;
    if (parts != RP_ALL && !repo_snap_copy(s_snap, RP_ALL & ~parts, s)) {     // out of memory: next trigger
        free(r);
        repo_snap_free(s);
        repo_gate_reset(&s_gate);
        return;
    }
    r->session = s_session;
    r->open = open;
    r->parts = parts;
    r->snap = s;
    snprintf(r->path, sizeof(r->path), "%s", s_path);
    if (s_has_info) {
        snprintf(r->git_dir, sizeof(r->git_dir), "%s", git_repo_str(&s_info, s_info.git_dir));
    }
    const TaskDesc d = { open ? "Opening the repository" : "Refreshing", s_path, TASK_READ, snapshot_work, snapshot_done, r };
    s_task = task_start(&d);
    if (!s_task) {      // queue full: try again on the next trigger
        repo_snap_free(r->snap);
        free(r);
        repo_gate_reset(&s_gate);
    }
}

// ---- GitHub -------------------------------------------------------------------------------------------------------

namespace {
struct RepoAuthResult {
    GhAuthStatus status;
};
struct RepoGhReq {
    char path[1024];
    char host[256];
    char owner[128];
    char name[128];
};
struct RepoGhResult {
    GhRepoInfo info;
    u8 fork_behavior;
};
}  // namespace

static RepoGhCacheEntry* gh_entry(const char* path, bool create) {
    for (RepoGhCacheEntry& e : s_gh_cache)
        if (e.path[0] && !_stricmp(e.path, path)) return &e;
    if (!create) return nullptr;
    RepoGhCacheEntry* e = &s_gh_cache[s_gh_next++ % ARRAY_COUNT(s_gh_cache)];
    *e = {};
    snprintf(e->path, sizeof(e->path), "%s", path);
    return e;
}

static void auth_work(TaskCtx* t) {
    RepoAuthResult* res = (RepoAuthResult*)calloc(1, sizeof(RepoAuthResult));
    if (!res) return;
    t->payload = res;
    t->ok = gh_auth_status(nullptr, &t->cancel, &res->status, &t->err);
}

static void auth_done(TaskCtx* t) {
    RepoAuthResult* res = (RepoAuthResult*)t->payload;
    s_auth_loading = false;
    if (res && t->ok) {
        // Nobody keeps a pointer across frames: workers get credentials through repo_cred_for_url copies.
        gh_auth_free(&s_auth);
        s_auth = res->status;
        res->status = {};
        s_has_auth = true;
        ensure_github(false);
    }
    if (res) {
        gh_auth_free(&res->status);
        free(res);
    }
}

static void start_auth(bool force) {
    if (!g_gh.ok || s_auth_loading) return;
    if (!force && s_has_auth && timer_now() - s_auth_time < 30.0) return;
    s_auth_time = timer_now();
    const TaskDesc d = { "Checking GitHub sign-in", "", TASK_READ, auth_work, auth_done, nullptr };
    if (task_start(&d)) s_auth_loading = true;
}

static void gh_work(TaskCtx* t) {
    RepoGhReq* r = (RepoGhReq*)t->user;
    RepoGhResult* res = (RepoGhResult*)calloc(1, sizeof(RepoGhResult));
    if (!res) return;
    t->payload = res;
    t->ok = gh_repo_info(r->host, r->owner, r->name, &t->cancel, &res->info, &t->err);
    if (t->ok && res->info.fork) tb_fork_behavior_get(r->path, &res->fork_behavior, nullptr);
}

static void gh_done(TaskCtx* t) {
    RepoGhReq* r = (RepoGhReq*)t->user;
    RepoGhResult* res = (RepoGhResult*)t->payload;
    if (RepoGhCacheEntry* e = gh_entry(r->path, false)) {
        e->gh.loading = false;
        if (res && t->ok) {
            e->gh.info = res->info;
            e->gh.fork_behavior = res->fork_behavior;
            e->gh.has_info = true;
            e->gh.error[0] = 0;
        } else if (!task_was_cancelled(t)) {
            snprintf(e->gh.error, sizeof(e->gh.error), "%s", t->err.msg);
        }
    }
    free(res);
    free(r);
}

// Origin (else the first remote) of the current snapshot -> parsed URL; fetches GhRepoInfo when it is a GitHub remote.
static void ensure_github(bool force) {
    if (!s_snap || !s_path[0]) return;
    RepoGhCacheEntry* e = gh_entry(s_path, true);
    const GitRemotes* rm = &s_snap->remotes;
    u32 ri = git_remotes_find(rm, "origin");
    if (ri == ~0u && rm->remotes.count) ri = 0;
    const char* url = ri == ~0u ? "" : git_remotes_str(rm, rm->remotes.data[ri].fetch_url);
    if (strcmp(e->origin, url) != 0 && !e->gh.loading) {       // origin added / changed: forget what we knew
        snprintf(e->origin, sizeof(e->origin), "%s", url);
        e->gh = {};
        force = true;
    }
    if (e->gh.loading || (e->gh.has_info && !force)) return;
    if (ri == ~0u) {
        e->gh.parsed = e->gh.is_github = false;
        return;
    }
    e->gh.parsed = gh_remote_url_parse(url, &e->gh.url);
    if (!e->gh.parsed) {
        e->gh.is_github = false;
        return;
    }
    e->gh.is_github = s_has_auth ? gh_auth_is_gh_url(&s_auth, url, nullptr, 0) : !_stricmp(e->gh.url.host, "github.com");
    if (!e->gh.is_github || !g_gh.ok) return;
    if (!s_has_auth && !force) return;      // wait for the login state (an Enterprise host may be ours)
    RepoGhReq* r = (RepoGhReq*)calloc(1, sizeof(RepoGhReq));
    if (!r) return;
    snprintf(r->path, sizeof(r->path), "%s", s_path);
    snprintf(r->host, sizeof(r->host), "%s", e->gh.url.host);
    snprintf(r->owner, sizeof(r->owner), "%s", e->gh.url.owner);
    snprintf(r->name, sizeof(r->name), "%s", e->gh.url.name);
    const TaskDesc d = { "Loading GitHub repository info", "", TASK_READ, gh_work, gh_done, r };
    if (task_start(&d)) e->gh.loading = true;
    else free(r);
}

// ---- file-system watcher ---------------------------------------------------------------------------------------------

// Each watcher has its own heap context: a thread that doesn't stop in time (CreateFileW / I/O stuck on an
// unresponsive network share) is detached and frees the context itself, so it never writes into the buffer of the next
// watcher nor waits on an event that gets reused. Its late reports carry an old generation and are dropped.
namespace {
struct RepoWatcher {
    volatile LONG refs;                         // the UI thread's + the thread's (freed by the last release)
    u32 gen;                                    // s_watch_gen at start: reports of older watchers are dropped
    HANDLE stop;                                // manual-reset, never reset
    wchar_t dir[1100];
    bool git_dir;                               // the shared git dir (repo_watch_parts_git), else the working tree
    char own[256];                              // git_dir: this worktree's folder under worktrees/ ("" = main)
    alignas(8) u8 buf[64 * 1024];               // ReadDirectoryChangesW output
};
}  // namespace

enum : u32 { WATCH_TREE, WATCH_GIT, WATCH_COUNT };
static RepoWatcher* s_watcher[WATCH_COUNT];
static HANDLE s_watch_thread[WATCH_COUNT];
static std::atomic<u32> s_watch_gen;
static std::atomic<u32> s_fs_parts;             // RepoPart bits of the changes seen since the last poll
static SRWLOCK s_watch_lock = SRWLOCK_INIT;     // guards s_watch_ignore (the current snapshot's set)
static const RepoIgnoreSet* s_watch_ignore;

static void watcher_release(RepoWatcher* w) {
    if (InterlockedDecrement(&w->refs) != 0) return;
    CloseHandle(w->stop);
    free(w);
}

static void watcher_set_ignore(const RepoIgnoreSet* set) {
    AcquireSRWLockExclusive(&s_watch_lock);
    s_watch_ignore = set;
    ReleaseSRWLockExclusive(&s_watch_lock);
}

// RepoPart bits of a change at `rel` (0: doesn't matter), with working files under ignored paths dropped.
static u32 watch_event_parts(const RepoWatcher* w, const char* rel) {
    if (w->git_dir) return repo_watch_parts_git(rel, w->own);
    const u32 parts = repo_watch_parts(rel);
    if (parts != RP_STATUS) return parts;       // (git never lists .git paths as ignored)
    AcquireSRWLockShared(&s_watch_lock);
    const bool ignored = repo_ignore_has(s_watch_ignore, rel);
    ReleaseSRWLockShared(&s_watch_lock);
    return ignored ? 0 : parts;
}

static void watch_loop(RepoWatcher* w) {
    HANDLE dir = CreateFileW(w->dir, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir == INVALID_HANDLE_VALUE) return;
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) {
        CloseHandle(dir);
        return;
    }
    u8* buf = w->buf;
    const DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
    RepoDebounce db = {};
    bool pending = false;
    u32 parts = 0;
    for (;;) {
        if (!pending) {
            ResetEvent(ov.hEvent);
            if (!ReadDirectoryChangesW(dir, buf, sizeof(w->buf), TRUE, filter, nullptr, &ov, nullptr)) break;
            pending = true;
        }
        const f64 wait = repo_debounce_wait(&db, timer_now(), 0.3);
        const HANDLE hs[2] = { w->stop, ov.hEvent };
        const DWORD r = WaitForMultipleObjects(2, hs, FALSE, wait < 0.0 ? INFINITE : (DWORD)(wait * 1000.0) + 1);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) {
            DWORD bytes = 0;
            pending = false;
            if (!GetOverlappedResult(dir, &ov, &bytes, FALSE)) break;
            if (bytes == 0 || bytes > sizeof(w->buf)) {
                parts |= RP_ALL;                             // buffer overflow: anything may have changed
                repo_debounce_event(&db, timer_now());
            } else {
                const DWORD head = (DWORD)offsetof(FILE_NOTIFY_INFORMATION, FileName);
                for (DWORD off = 0; off + head <= bytes;) {
                    const FILE_NOTIFY_INFORMATION* n = (const FILE_NOTIFY_INFORMATION*)(buf + off);
                    const DWORD avail = (bytes - off - head) / 2;   // wchars of this record within the buffer
                    u32 len = n->FileNameLength / 2;
                    if (len > avail) len = avail;
                    if (len > 1023) len = 1023;
                    wchar_t name[1024];
                    memcpy(name, n->FileName, len * sizeof(wchar_t));
                    name[len] = 0;
                    char rel[3100];
                    const u32 p = utf8_from_wide(rel, sizeof(rel), name) ? watch_event_parts(w, rel) : RP_STATUS;
                    if (p) {
                        parts |= p;
                        repo_debounce_event(&db, timer_now());
                    }
                    if (!n->NextEntryOffset || n->NextEntryOffset % 4 || n->NextEntryOffset >= bytes - off) break;
                    off += n->NextEntryOffset;
                }
            }
        }
        if (repo_debounce_fire(&db, timer_now(), 0.3)) {
            if (WaitForSingleObject(w->stop, 0) == WAIT_OBJECT_0 || w->gen != s_watch_gen.load()) break;   // stopped
            s_fs_parts.fetch_or(parts);
            parts = 0;
            if (s_hwnd) PostMessageW(s_hwnd, WM_NULL, 0, 0);
        }
    }
    if (pending) {
        CancelIoEx(dir, &ov);
        DWORD bytes;
        GetOverlappedResult(dir, &ov, &bytes, TRUE);
    }
    CloseHandle(ov.hEvent);
    CloseHandle(dir);
}

static DWORD WINAPI watch_thread(void* arg) {
    RepoWatcher* w = (RepoWatcher*)arg;
    watch_loop(w);
    watcher_release(w);
    return 0;
}

static void watcher_stop() {
    bool any = false;
    for (u32 i = 0; i < WATCH_COUNT; ++i) any |= s_watcher[i] != nullptr;
    if (!any) return;
    s_watch_gen.fetch_add(1);                   // late reports of these watchers are dropped
    for (u32 i = 0; i < WATCH_COUNT; ++i)
        if (s_watcher[i]) SetEvent(s_watcher[i]->stop);
    for (u32 i = 0; i < WATCH_COUNT; ++i) {
        if (s_watch_thread[i]) {
            WaitForSingleObject(s_watch_thread[i], 2000);  // timed out: the thread is detached and frees its context on exit
            CloseHandle(s_watch_thread[i]);
            s_watch_thread[i] = nullptr;
        }
        if (s_watcher[i]) watcher_release(s_watcher[i]);
        s_watcher[i] = nullptr;
    }
    s_fs_parts.store(0);
}

static void watcher_add(u32 slot, const char* dir, bool git_dir, const char* own) {
    if (!dir || !dir[0]) return;
    RepoWatcher* w = (RepoWatcher*)calloc(1, sizeof(RepoWatcher));
    if (!w) return;
    if (!wide_from_utf8(w->dir, ARRAY_COUNT(w->dir), dir) || !(w->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr))) {
        free(w);
        return;
    }
    for (wchar_t* p = w->dir; *p; ++p)
        if (*p == L'/') *p = L'\\';
    w->git_dir = git_dir;
    snprintf(w->own, sizeof(w->own), "%s", own ? own : "");
    w->gen = s_watch_gen.load();
    w->refs = 2;
    s_watch_thread[slot] = CreateThread(nullptr, 128 * 1024, watch_thread, w, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!s_watch_thread[slot]) w->refs = 1;     // only ours
    s_watcher[slot] = w;
}

// The working tree, and the shared git dir when it isn't inside it (a linked worktree, a separate git dir): HEAD,
// index, refs and config changes made there would go unseen otherwise.
static void watcher_start(const GitRepoInfo* info) {
    watcher_stop();
    const char* top = git_repo_str(info, info->toplevel);
    const char* common = git_repo_str(info, info->common_dir);
    watcher_add(WATCH_TREE, top, false, nullptr);
    if (!common[0] || repo_path_under(common, top)) return;
    char own[256];
    if (!repo_worktree_own(git_repo_str(info, info->git_dir), common, own, sizeof(own))) return;
    watcher_add(WATCH_GIT, common, true, own);
}

// ---- session ----------------------------------------------------------------------------------------------------

static void on_task_done(u8 kind, const char* repo, bool) {
    if (kind == TASK_WRITE && s_path[0] && repo && !_stricmp(repo, s_path)) repo_refresh();
}

static const char* selected_path() {
    const i32 i = g_settings.selected_repo;
    return i >= 0 && (u32)i < g_settings.repo_count ? g_settings.repos[i].path : nullptr;
}

static void close_repo() {
    watcher_stop();
    if (s_task) task_cancel(s_task);
    s_task = 0;
    ++s_session;
    watcher_set_ignore(nullptr);
    repo_snap_free(s_snap);
    s_snap = nullptr;
    git_repo_info_free(&s_info);
    s_has_info = false;
    repo_gate_reset(&s_gate);
    s_path[0] = 0;
    s_error[0] = 0;
    s_state = REPO_NONE;
}

static void open_repo(const char* path) {
    close_repo();
    if (!path || !path[0]) return;
    snprintf(s_path, sizeof(s_path), "%s", path);
    s_state = REPO_OPENING;
    repo_gate_request(&s_gate);
    start_snapshot(true, RP_ALL);
}

// Watcher-driven: only the parts the changes can affect (RP_FILES alone = re-read the state files).
static void refresh_parts(u32 parts) {
    if (!s_path[0] || (s_state != REPO_READY && s_state != REPO_OPENING)) return;
    if (repo_gate_request(&s_gate, parts)) start_snapshot(false, parts);
}

void repo_init(void* hwnd) {
    s_hwnd = (HWND)hwnd;
    tasks_set_observer(on_task_done);
    start_auth(true);
}

void repo_shutdown() {
    close_repo();
    gh_auth_free(&s_auth);
    s_has_auth = false;
}

bool repo_poll() {
    wake_poll();
    bool changed = false;
    const char* want = selected_path();
    if (!want ? s_path[0] != 0 : _stricmp(want, s_path) != 0) {
        open_repo(want);
        changed = true;
    }
    if (const u32 parts = s_fs_parts.exchange(0)) {
        refresh_parts(parts);
        changed = true;
    }
    return changed;
}

void repo_app_activated() {
    repo_refresh();
    start_auth(false);
}

void repo_refresh() {
    if (!s_path[0] || s_state == REPO_NONE) return;
    if (s_state == REPO_MISSING || s_state == REPO_ERROR) {
        repo_reopen();
        return;
    }
    if (repo_gate_request(&s_gate, RP_ALL)) start_snapshot(false, RP_ALL);
}

void repo_reopen() {
    char path[1024];
    snprintf(path, sizeof(path), "%s", s_path);
    if (path[0]) open_repo(path);
}

void repo_refresh_github() {
    start_auth(true);
    ensure_github(true);
}

u8 repo_state() { return s_state; }
const char* repo_path() { return s_path[0] ? s_path : nullptr; }
const char* repo_error() { return s_error; }
const GitRepoInfo* repo_info() { return s_has_info ? &s_info : nullptr; }
const RepoSnap* repo_snap() { return s_snap; }
bool repo_refreshing() { return s_task != 0; }
const GhAuthStatus* repo_gh_auth() { return s_has_auth ? &s_auth : nullptr; }
bool repo_gh_auth_loading() { return s_auth_loading; }

const RepoGitHub* repo_github() {
    if (!s_path[0]) return &s_gh_none;
    const RepoGhCacheEntry* e = gh_entry(s_path, false);
    return e ? &e->gh : &s_gh_none;
}

bool repo_cred_for_url(const char* url, char* host, u32 host_cap, char* helper, u32 helper_cap) {
    if (host_cap) host[0] = 0;
    if (helper_cap) helper[0] = 0;
    if (!s_has_auth) return false;
    return gh_auth_for_url(&s_auth, url, host, host_cap, helper, helper_cap);
}

void repo_set_fork_behavior(u8 behavior) {
    if (RepoGhCacheEntry* e = s_path[0] ? gh_entry(s_path, false) : nullptr) e->gh.fork_behavior = behavior;
}

// ---- timing -------------------------------------------------------------------------------------------------------

static const UINT_PTR WAKE_TIMER_ID = 0x4C57;
static f64 s_wake_due = -1.0;

void repo_wake_at(f64 t) {
    if (!s_hwnd) return;
    if (s_wake_due >= 0.0 && s_wake_due <= t) return;
    s_wake_due = t;
    const f64 ms = (t - timer_now()) * 1000.0;
    SetTimer(s_hwnd, WAKE_TIMER_ID, ms < 10.0 ? 10u : ms > 2.0e9 ? 2000000000u : (UINT)ms + 1u, nullptr);
}

static void wake_poll() {
    if (s_wake_due < 0.0 || timer_now() < s_wake_due) return;
    KillTimer(s_hwnd, WAKE_TIMER_ID);
    s_wake_due = -1.0;
}

bool repo_window_active() { return s_hwnd && GetForegroundWindow() == s_hwnd; }

// ---- snapshot helpers ----------------------------------------------------------------------------------------------

const char* repo_branch_name(const RepoSnap* s) { return s ? git_status_str(&s->status, s->status.branch_head) : ""; }

const char* repo_head_short(const RepoSnap* s, char* buf, u32 cap) {
    if (cap) buf[0] = 0;
    if (!s) return buf;
    snprintf(buf, cap, "%.7s", git_status_str(&s->status, s->status.branch_oid));
    return buf;
}

const char* repo_upstream_remote(const RepoSnap* s) {
    if (!s || !s->status.upstream || s->refs.head >= s->refs.branches.count) return "";
    return git_refs_str(&s->refs, s->refs.branches.data[s->refs.head].remote);
}

const GitBranch* repo_head_branch(const RepoSnap* s) {
    if (!s || s->refs.head >= s->refs.branches.count) return nullptr;
    return &s->refs.branches.data[s->refs.head];
}

const char* repo_upstream_branch(const RepoSnap* s) {
    const GitBranch* b = repo_head_branch(s);
    if (!b || !s->status.upstream) return "";
    const char* full = git_refs_str(&s->refs, b->upstream_name);     // "origin/feature/x"
    const char* remote = git_refs_str(&s->refs, b->remote);
    const size_t n = strlen(remote);
    return n && !strncmp(full, remote, n) && full[n] == '/' ? full + n + 1 : "";
}

const char* repo_upstream_sha(const RepoSnap* s) {
    const GitBranch* b = repo_head_branch(s);
    if (!b || !b->upstream_name) return "";
    const u32 i = git_refs_find(&s->refs, git_refs_str(&s->refs, b->upstream_name), true);
    return i == ~0u ? "" : git_refs_str(&s->refs, s->refs.branches.data[i].sha);
}

const char* repo_remote_url(const RepoSnap* s, const char* remote) {
    if (!s || !remote || !remote[0]) return "";
    const u32 i = git_remotes_find(&s->remotes, remote);
    return i == ~0u ? "" : git_remotes_str(&s->remotes, s->remotes.remotes.data[i].fetch_url);
}

bool repo_worktree_dirty(const RepoSnap* s) {
    if (!s) return false;
    for (u32 i = 0; i < s->status.entries.count; ++i)
        if (s->status.entries.data[i].kind != GSK_IGNORED) return true;
    return false;
}
