#include "app/tasks.h"
#include <windows.h>
#include <stddef.h>
#include <string.h>

namespace {
struct TaskSlot {
    TaskCtx ctx;
    TaskWorkFn work;
    TaskDoneFn done;
    u8 kind, state;
    u64 seq;                        // start order
    u64 done_seq;                   // completion order
    f32 fraction;
    char label[96];
    char text[160];
    char repo[1024];
};
}  // namespace

static TaskSlot s_slots[TASKS_MAX];
static SRWLOCK s_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_cv = CONDITION_VARIABLE_INIT;
static HANDLE s_threads[8];
static u32 s_thread_count;
static HWND s_hwnd;
static bool s_quit;
static u64 s_seq, s_done_seq;
static u32 s_next_id = 1;
static TaskObserverFn s_observer;

void tasks_set_observer(TaskObserverFn fn) { s_observer = fn; }

static TaskSlot* slot_of(TaskCtx* t) { return (TaskSlot*)((char*)t - offsetof(TaskSlot, ctx)); }

static TaskSlot* find(u32 id) {
    for (TaskSlot& s : s_slots)
        if (s.state != TASK_FREE && s.ctx.id == id) return &s;
    return nullptr;
}

// Lock held. The oldest queued task that may start: reads always, a write when no other write of its repository
// is running or queued before it.
static TaskSlot* pick_runnable() {
    TaskSlot* best = nullptr;
    for (TaskSlot& s : s_slots) {
        if (s.state != TASK_QUEUED || (best && s.seq > best->seq)) continue;
        if (s.kind == TASK_WRITE) {
            bool blocked = false;
            for (const TaskSlot& o : s_slots) {
                if (&o == &s || o.kind != TASK_WRITE || _stricmp(o.repo, s.repo) != 0) continue;
                if (o.state == TASK_RUNNING || (o.state == TASK_QUEUED && o.seq < s.seq)) { blocked = true; break; }
            }
            if (blocked) continue;
        }
        best = &s;
    }
    return best;
}

static void wake_ui() {
    if (s_hwnd) PostMessageW(s_hwnd, WM_NULL, 0, 0);
}

static DWORD WINAPI worker(void*) {
    for (;;) {
        AcquireSRWLockExclusive(&s_lock);
        TaskSlot* s = nullptr;
        while (!s_quit && !(s = pick_runnable())) SleepConditionVariableSRW(&s_cv, &s_lock, INFINITE, 0);
        if (!s) {
            ReleaseSRWLockExclusive(&s_lock);
            return 0;
        }
        s->state = TASK_RUNNING;
        ReleaseSRWLockExclusive(&s_lock);

        if (!task_was_cancelled(&s->ctx)) s->work(&s->ctx);
        if (task_was_cancelled(&s->ctx)) s->ctx.ok = false;

        AcquireSRWLockExclusive(&s_lock);
        s->state = TASK_DONE;
        s->done_seq = ++s_done_seq;
        ReleaseSRWLockExclusive(&s_lock);
        WakeAllConditionVariable(&s_cv);    // a finished write may unblock the next one of its repository
        wake_ui();
    }
}

void tasks_init(void* hwnd, u32 workers) {
    s_hwnd = (HWND)hwnd;
    s_quit = false;
    if (workers < 1) workers = 1;
    if (workers > ARRAY_COUNT(s_threads)) workers = ARRAY_COUNT(s_threads);
    for (u32 i = 0; i < workers; ++i) {
        HANDLE h = CreateThread(nullptr, 256 * 1024, worker, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (h) s_threads[s_thread_count++] = h;
    }
}

void tasks_shutdown(u32 wait_ms) {
    AcquireSRWLockExclusive(&s_lock);
    s_quit = true;
    for (TaskSlot& s : s_slots) {
        if (s.state == TASK_QUEUED) s.state = TASK_FREE;
        s.ctx.cancel.store(true);
    }
    ReleaseSRWLockExclusive(&s_lock);
    WakeAllConditionVariable(&s_cv);
    if (s_thread_count) WaitForMultipleObjects(s_thread_count, s_threads, TRUE, wait_ms);
    // Workers still inside a task after the wait are left to the process exit (their children die with the job).
    for (u32 i = 0; i < s_thread_count; ++i) CloseHandle(s_threads[i]);
    s_thread_count = 0;
    s_hwnd = nullptr;
}

u32 task_start(const TaskDesc* d) {
    if (!d || !d->work) return 0;
    AcquireSRWLockExclusive(&s_lock);
    TaskSlot* s = nullptr;
    for (TaskSlot& x : s_slots)
        if (x.state == TASK_FREE) { s = &x; break; }
    u32 id = 0;
    if (s && !s_quit) {
        id = s_next_id++;
        if (!s_next_id) s_next_id = 1;
        s->ctx.id = id;
        s->ctx.user = d->user;
        s->ctx.cancel.store(false);
        s->ctx.ok = false;
        s->ctx.err.msg[0] = 0;
        s->ctx.payload = nullptr;
        s->work = d->work;
        s->done = d->done;
        s->kind = d->kind == TASK_WRITE ? TASK_WRITE : TASK_READ;
        s->seq = ++s_seq;
        s->done_seq = 0;
        s->fraction = -1.0f;
        strncpy_s(s->label, d->label ? d->label : "", _TRUNCATE);
        s->text[0] = 0;
        strncpy_s(s->repo, d->repo ? d->repo : "", _TRUNCATE);
        s->state = TASK_QUEUED;
    }
    ReleaseSRWLockExclusive(&s_lock);
    if (id) WakeAllConditionVariable(&s_cv);
    return id;
}

// Lock held. A queued task completes as cancelled without running.
static void cancel_slot(TaskSlot* s) {
    s->ctx.cancel.store(true);
    if (s->state == TASK_QUEUED) {
        s->state = TASK_DONE;
        s->ctx.ok = false;
        s->done_seq = ++s_done_seq;
    }
}

void task_cancel(u32 id) {
    AcquireSRWLockExclusive(&s_lock);
    TaskSlot* s = find(id);
    const bool queued = s && s->state == TASK_QUEUED;
    if (s) cancel_slot(s);
    ReleaseSRWLockExclusive(&s_lock);
    if (queued) {
        WakeAllConditionVariable(&s_cv);
        wake_ui();
    }
}

void tasks_cancel_all() {
    AcquireSRWLockExclusive(&s_lock);
    for (TaskSlot& s : s_slots)
        if (s.state == TASK_QUEUED || s.state == TASK_RUNNING) cancel_slot(&s);
    ReleaseSRWLockExclusive(&s_lock);
    WakeAllConditionVariable(&s_cv);
    wake_ui();
}

bool tasks_poll() {
    bool any = false;
    for (;;) {
        // One at a time, oldest completion first; callbacks run unlocked (they may start tasks).
        AcquireSRWLockExclusive(&s_lock);
        TaskSlot* next = nullptr;
        for (TaskSlot& s : s_slots)
            if (s.state == TASK_DONE && (!next || s.done_seq < next->done_seq)) next = &s;
        ReleaseSRWLockExclusive(&s_lock);
        if (!next) break;
        any = true;
        if (next->done) next->done(&next->ctx);
        if (s_observer) s_observer(next->kind, next->repo, next->ctx.ok);
        AcquireSRWLockExclusive(&s_lock);
        next->state = TASK_FREE;
        ReleaseSRWLockExclusive(&s_lock);
    }
    return any;
}

bool tasks_busy() {
    AcquireSRWLockShared(&s_lock);
    bool busy = false;
    for (const TaskSlot& s : s_slots)      // finished but not polled yet counts: its callback is still due
        if (s.state != TASK_FREE) { busy = true; break; }
    ReleaseSRWLockShared(&s_lock);
    return busy;
}

static void fill_info(const TaskSlot* s, TaskInfo* out) {
    out->id = s->ctx.id;
    out->kind = s->kind;
    out->state = s->state;
    out->fraction = s->fraction;
    memcpy(out->label, s->label, sizeof(out->label));
    memcpy(out->text, s->text, sizeof(out->text));
}

u32 tasks_list(TaskInfo* out, u32 cap) {
    AcquireSRWLockShared(&s_lock);
    u32 n = 0;
    u64 last = 0;
    // Start order: repeatedly take the smallest seq above the last one (TASKS_MAX is small).
    while (n < cap) {
        const TaskSlot* next = nullptr;
        for (const TaskSlot& s : s_slots)
            if ((s.state == TASK_QUEUED || s.state == TASK_RUNNING) && s.seq > last && (!next || s.seq < next->seq)) next = &s;
        if (!next) break;
        fill_info(next, &out[n++]);
        last = next->seq;
    }
    ReleaseSRWLockShared(&s_lock);
    return n;
}

bool task_info(u32 id, TaskInfo* out) {
    AcquireSRWLockShared(&s_lock);
    const TaskSlot* s = find(id);
    if (s) fill_info(s, out);
    ReleaseSRWLockShared(&s_lock);
    return s != nullptr;
}

void task_progress(TaskCtx* t, f32 fraction, const char* text) {
    TaskSlot* s = slot_of(t);
    AcquireSRWLockExclusive(&s_lock);
    s->fraction = fraction > 1.0f ? 1.0f : fraction;
    if (text) strncpy_s(s->text, text, _TRUNCATE);
    ReleaseSRWLockExclusive(&s_lock);
}

void task_progress_fn(void* task_ctx, f32 fraction, const char* text) { task_progress((TaskCtx*)task_ctx, fraction, text); }
