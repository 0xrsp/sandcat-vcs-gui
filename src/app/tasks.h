#pragma once
// Background tasks (docs/DESIGN.md §6.5): every git / gh call of the GUI runs as a task on a worker thread, with a
// progress line + fraction, a cancel flag and a result handed to a completion callback on the UI thread.
//
// Scheduling: write tasks with the same `repo` key run one at a time in start order (FIFO); read tasks run as soon as
// a worker is free, concurrently with anything. Workers wake the UI with PostMessage(hwnd, WM_NULL); tasks_poll (from
// ui_poll, UI thread) runs the completion callbacks in completion order.
//
// Typical use:
//     static void work(TaskCtx* t) {          // worker thread
//         Req* r = (Req*)t->user;
//         t->ok = git_fetch(r->repo, ..., &t->cancel, task_progress_fn, t, &t->err);
//     }
//     static void done(TaskCtx* t) {          // UI thread
//         if (!t->ok && !task_was_cancelled(t)) ui_error_show("Fetch failed", t->err.msg, nullptr);
//         free(t->user);
//     }
//     TaskDesc d = { "Fetching origin", repo_path, TASK_WRITE, work, done, req };
//     task_start(&d);
#include "core/err.h"
#include <atomic>

enum TaskKind : u8 { TASK_READ, TASK_WRITE };
enum TaskState : u8 { TASK_FREE, TASK_QUEUED, TASK_RUNNING, TASK_DONE };

struct TaskCtx {
    u32 id;
    void* user;                     // TaskDesc.user
    std::atomic<bool> cancel;       // set by task_cancel / shutdown: pass &t->cancel to git_run / gh_run / proc_run
    // Result, written by the worker, read by the completion callback.
    bool ok;
    Err err;                        // message when !ok (git's / gh's words)
    void* payload;                  // the worker's output; the completion callback owns it
};

typedef void (*TaskWorkFn)(TaskCtx* t);     // worker thread
typedef void (*TaskDoneFn)(TaskCtx* t);     // UI thread, also for cancelled tasks (free t->user / t->payload here)

struct TaskDesc {
    const char* label;              // shown in progress UIs ("Fetching origin"); copied
    const char* repo;               // serialization key of write tasks (repository path); copied, null = ""
    u8 kind;                        // TaskKind
    TaskWorkFn work;
    TaskDoneFn done;                // optional
    void* user;
};

// Snapshot of one task for progress displays.
struct TaskInfo {
    u32 id;
    u8 kind, state;                 // TaskKind, TaskState
    f32 fraction;                   // 0..1, < 0 = indeterminate
    char label[96];
    char text[160];                 // last progress line
};

constexpr u32 TASKS_MAX = 64;       // queued + running + finished-but-not-polled

void tasks_init(void* hwnd, u32 workers);       // hwnd: wake-up target (null in tests); workers: threads (1..8)
// Cancels everything, drops queued tasks (no callbacks) and waits up to `wait_ms` for running ones.
void tasks_shutdown(u32 wait_ms);

u32 task_start(const TaskDesc* d);      // task id (never 0), 0 when TASKS_MAX tasks are pending
void task_cancel(u32 id);               // queued: completes as cancelled without running; running: sets its flag
void tasks_cancel_all();
bool tasks_poll();                      // UI thread: completion callbacks; true when any task finished
// Called on the UI thread after each task's completion callback (the repository session refreshes after writes).
typedef void (*TaskObserverFn)(u8 kind, const char* repo, bool ok);
void tasks_set_observer(TaskObserverFn fn);
bool tasks_busy();                      // any task queued, running, or finished with its callback not run yet
u32 tasks_list(TaskInfo* out, u32 cap); // queued + running tasks in start order
bool task_info(u32 id, TaskInfo* out);  // false when unknown / already polled

// Worker side.
void task_progress(TaskCtx* t, f32 fraction, const char* text);    // any thread; text may be null (keep the old)
void task_progress_fn(void* task_ctx, f32 fraction, const char* text);  // ProgressFn adapter: user = the TaskCtx
inline bool task_was_cancelled(const TaskCtx* t) { return t->cancel.load(std::memory_order_relaxed); }
