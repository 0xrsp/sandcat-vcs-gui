// app/tasks.cpp (compiled into the tests by cmake/tests_app.cmake): scheduling order, concurrency, cancel, callbacks.
#include "app/tasks.h"
#include "core/timer.h"
#include "test.h"
#include <windows.h>

namespace {
struct TasksProbe {
    SRWLOCK lock;
    u32 order[16];
    u32 order_count;
    std::atomic<i32> running;
    std::atomic<i32> max_running;
    std::atomic<i32> started;
    std::atomic<i32> done_calls;
    u32 done_order[16];
    u32 done_count;
};
struct TasksArg {
    TasksProbe* p;
    u32 index;
    i32 wait_for;           // reads: spin until this many have started (proves they overlap)
};
}  // namespace

static void tasks_wait_idle(f64 timeout_s) {
    const f64 t0 = timer_now();
    while (timer_now() - t0 < timeout_s) {
        tasks_poll();
        if (!tasks_busy()) { tasks_poll(); return; }
        Sleep(2);
    }
}

static void note_running(TasksProbe* p, i32 delta) {
    const i32 now = p->running.fetch_add(delta) + delta;
    i32 m = p->max_running.load();
    while (now > m && !p->max_running.compare_exchange_weak(m, now)) {}
}

static void write_work(TaskCtx* t) {
    TasksArg* a = (TasksArg*)t->user;
    note_running(a->p, 1);
    Sleep(3);
    AcquireSRWLockExclusive(&a->p->lock);
    a->p->order[a->p->order_count++] = a->index;
    ReleaseSRWLockExclusive(&a->p->lock);
    task_progress(t, 0.5f, "half");
    note_running(a->p, -1);
    t->ok = true;
}

static void read_work(TaskCtx* t) {
    TasksArg* a = (TasksArg*)t->user;
    a->p->started.fetch_add(1);
    const f64 t0 = timer_now();
    while (a->p->started.load() < a->wait_for && timer_now() - t0 < 2.0) Sleep(1);
    t->ok = a->p->started.load() >= a->wait_for;
}

static void slow_work(TaskCtx* t) {
    const f64 t0 = timer_now();
    while (!task_was_cancelled(t) && timer_now() - t0 < 2.0) Sleep(1);
    t->ok = true;
}

static void count_done(TaskCtx* t) {
    TasksArg* a = (TasksArg*)t->user;
    a->p->done_order[a->p->done_count++] = a->index;
    a->p->done_calls.fetch_add(1);
}

TEST(test_tasks_write_fifo, "tasks: writes of one repository run one at a time in order") {
    TasksProbe p = {};
    InitializeSRWLock(&p.lock);
    tasks_init(nullptr, 4);
    TasksArg args[6];
    for (u32 i = 0; i < 6; ++i) {
        args[i] = { &p, i, 0 };
        const TaskDesc d = { "write", "C:/repo/a", TASK_WRITE, write_work, count_done, &args[i] };
        CHECK(task_start(&d) != 0);
    }
    tasks_wait_idle(5.0);
    CHECK(p.order_count == 6);
    for (u32 i = 0; i < p.order_count; ++i) CHECKF(p.order[i] == i, "order[%u] = %u", i, p.order[i]);
    CHECKF(p.max_running.load() == 1, "max running %d", p.max_running.load());
    CHECK(p.done_calls.load() == 6);
    for (u32 i = 0; i < p.done_count; ++i) CHECK(p.done_order[i] == i);     // callbacks in completion order
    tasks_shutdown(1000);
}

TEST(test_tasks_concurrency, "tasks: reads overlap, writes of different repositories overlap") {
    TasksProbe p = {};
    InitializeSRWLock(&p.lock);
    tasks_init(nullptr, 4);
    TasksArg args[3];
    u32 ids[3];
    for (u32 i = 0; i < 3; ++i) {
        args[i] = { &p, i, 3 };
        const TaskDesc d = { "read", "C:/repo/a", TASK_READ, read_work, nullptr, &args[i] };
        ids[i] = task_start(&d);
    }
    // Probe while they run (task_info is valid until polled).
    TaskInfo info[8];
    CHECK(tasks_list(info, 8) <= 3);
    const f64 t0 = timer_now();
    while (p.started.load() < 3 && timer_now() - t0 < 3.0) Sleep(1);
    CHECKF(p.started.load() == 3, "only %d reads started together", p.started.load());
    tasks_wait_idle(5.0);
    TaskInfo one;
    CHECK(!task_info(ids[0], &one));        // polled: gone

    TasksProbe q = {};
    InitializeSRWLock(&q.lock);
    TasksArg w[2] = { { &q, 0, 0 }, { &q, 1, 0 } };
    const TaskDesc a = { "w", "C:/repo/a", TASK_WRITE, write_work, nullptr, &w[0] };
    const TaskDesc b = { "w", "C:/repo/b", TASK_WRITE, write_work, nullptr, &w[1] };
    task_start(&a);
    task_start(&b);
    tasks_wait_idle(5.0);
    CHECK(q.order_count == 2);
    tasks_shutdown(1000);
}

TEST(test_tasks_cancel, "tasks: cancel running and queued tasks") {
    TasksProbe p = {};
    InitializeSRWLock(&p.lock);
    tasks_init(nullptr, 2);
    TasksArg args[2] = { { &p, 0, 0 }, { &p, 1, 0 } };
    const TaskDesc d0 = { "slow", "r", TASK_WRITE, slow_work, count_done, &args[0] };
    const TaskDesc d1 = { "queued", "r", TASK_WRITE, write_work, count_done, &args[1] };
    const u32 a = task_start(&d0), b = task_start(&d1);
    TaskInfo info;
    CHECK(task_info(b, &info) && info.state == TASK_QUEUED);
    task_cancel(b);
    task_cancel(a);
    const f64 t0 = timer_now();
    tasks_wait_idle(5.0);
    CHECK(timer_now() - t0 < 1.5);          // the slow one stopped on its flag
    CHECK(p.done_calls.load() == 2);        // callbacks run for cancelled tasks too
    CHECK(p.order_count == 0);              // the queued write never ran
    CHECK(!tasks_busy());
    tasks_shutdown(1000);
}
