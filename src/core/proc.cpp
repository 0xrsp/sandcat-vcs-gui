#include "core/proc.h"
#include "core/file.h"
#include "core/text.h"
#include "core/timer.h"
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

// ---- helpers ---------------------------------------------------------------------------------------

static void wvec_append(Vec<wchar_t>* v, const wchar_t* s, u32 n) {
    if (!vec_reserve(v, v->count + n + 1)) return;
    memcpy(v->data + v->count, s, n * sizeof(wchar_t));
    v->count += n;
    v->data[v->count] = 0;
}

static void wvec_push(Vec<wchar_t>* v, wchar_t c) { wvec_append(v, &c, 1); }

// UTF-8 -> heap UTF-16 (free()). Null on failure.
static wchar_t* wide_dup(const char* s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0) return nullptr;
    wchar_t* w = (wchar_t*)malloc((size_t)n * sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

void proc_quote_arg(Vec<wchar_t>* cmd, const wchar_t* arg) {
    if (cmd->count) wvec_push(cmd, L' ');
    if (arg[0] && !wcspbrk(arg, L" \t\n\v\"")) {
        wvec_append(cmd, arg, (u32)wcslen(arg));
        return;
    }
    wvec_push(cmd, L'"');
    for (const wchar_t* p = arg;; ++p) {
        u32 slashes = 0;
        while (*p == L'\\') { ++p; ++slashes; }
        if (!*p) {
            for (u32 i = 0; i < slashes * 2; ++i) wvec_push(cmd, L'\\');      // before the closing quote
            break;
        }
        if (*p == L'"') {
            for (u32 i = 0; i < slashes * 2 + 1; ++i) wvec_push(cmd, L'\\');
        } else {
            for (u32 i = 0; i < slashes; ++i) wvec_push(cmd, L'\\');
        }
        wvec_push(cmd, *p);
    }
    wvec_push(cmd, L'"');
}

static bool file_exists_w(const wchar_t* p) {
    const DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool is_absolute_w(const wchar_t* p) {
    return (p[0] && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) || (p[0] == L'\\' && p[1] == L'\\');
}

// Only real programs run: CreateProcess starts a .bat / .cmd through cmd.exe, which re-parses the whole command line
// (`&`, `|`, `%` in a file name argument would run commands), so those are never started, not even by full path.
static bool runnable_ext_w(const wchar_t* name) {
    const wchar_t* base = name;
    for (const wchar_t* p = name; *p; ++p)
        if (*p == L'\\' || *p == L'/') base = p + 1;
    const wchar_t* dot = wcsrchr(base, L'.');
    return dot && (!_wcsicmp(dot, L".exe") || !_wcsicmp(dot, L".com"));
}

// PATH search that never looks in the current directory or the exe's directory (a repository could plant a git.exe).
static bool find_exe_w(const wchar_t* name, wchar_t* out, u32 cap) {
    if (wcschr(name, L'\\') || wcschr(name, L'/')) {
        if (!is_absolute_w(name) || !runnable_ext_w(name) || !file_exists_w(name)) return false;
        return wcsncpy_s(out, cap, name, _TRUNCATE) == 0;
    }
    const bool has_ext = wcschr(name, L'.') != nullptr;
    if (has_ext && !runnable_ext_w(name)) return false;
    static const wchar_t* exts[] = { L".exe", L".com" };
    wchar_t path[32768];
    if (!GetEnvironmentVariableW(L"PATH", path, ARRAY_COUNT(path))) return false;
    for (wchar_t* ctx = nullptr, *dir = wcstok_s(path, L";", &ctx); dir; dir = wcstok_s(nullptr, L";", &ctx)) {
        if (*dir == L'"') {
            ++dir;
            if (wchar_t* q = wcschr(dir, L'"')) *q = 0;
        }
        if (!is_absolute_w(dir)) continue;
        const u32 n = has_ext ? 1 : ARRAY_COUNT(exts);
        for (u32 i = 0; i < n; ++i) {
            wchar_t cand[MAX_PATH * 2];
            const size_t dl = wcslen(dir);
            const bool slash = dl && (dir[dl - 1] == L'\\' || dir[dl - 1] == L'/');
            swprintf(cand, ARRAY_COUNT(cand), L"%s%s%s%s", dir, slash ? L"" : L"\\", name, has_ext ? L"" : exts[i]);
            if (file_exists_w(cand)) return wcsncpy_s(out, cap, cand, _TRUNCATE) == 0;
        }
    }
    return false;
}

static void not_found(const char* exe, char* out, u32 cap) {
    const char* dot = exe ? strrchr(exe, '.') : nullptr;
    if (dot && (!_stricmp(dot, ".bat") || !_stricmp(dot, ".cmd")))
        snprintf(out, cap, "%s: batch files are not started (only .exe / .com programs)", exe);
    else
        snprintf(out, cap, "%s not found", exe ? exe : "(null)");
}

bool proc_find_exe(const char* name, char* out, u32 cap) {
    wchar_t* w = wide_dup(name);
    if (!w) return false;
    wchar_t found[MAX_PATH * 2];
    const bool ok = find_exe_w(w, found, ARRAY_COUNT(found));
    free(w);
    return ok && utf8_from_wide(out, cap, found) > 0;
}

// Inherited environment block with `env` applied ("NAME=value" sets, "NAME=" removes). free() the result.
static wchar_t* build_env(const char* const* env, u32 count) {
    if (!count) return nullptr;
    wchar_t** over = (wchar_t**)calloc(count, sizeof(wchar_t*));
    if (!over) return nullptr;
    for (u32 i = 0; i < count; ++i) over[i] = wide_dup(env[i]);
    auto name_len = [](const wchar_t* s) {
        const wchar_t* eq = wcschr(s + (s[0] == L'=' ? 1 : 0), L'=');     // "=C:=C:\x" entries start with '='
        return eq ? (u32)(eq - s) : (u32)wcslen(s);
    };
    Vec<wchar_t> blk = {};
    wchar_t* cur = GetEnvironmentStringsW();
    for (const wchar_t* e = cur; e && *e; e += wcslen(e) + 1) {
        const u32 nl = name_len(e);
        bool overridden = false;
        for (u32 i = 0; i < count && !overridden; ++i)
            overridden = over[i] && name_len(over[i]) == nl && _wcsnicmp(over[i], e, nl) == 0;
        if (overridden) continue;
        wvec_append(&blk, e, (u32)wcslen(e) + 1);
    }
    if (cur) FreeEnvironmentStringsW(cur);
    // The last entry for a name wins ("GIT_X=" from a fixed list, then "GIT_X=1" from the caller): one entry each.
    for (u32 i = 0; i < count; ++i) {
        if (!over[i]) continue;
        const u32 nl = name_len(over[i]);
        bool later = false;
        for (u32 j = i + 1; j < count && !later; ++j)
            later = over[j] && name_len(over[j]) == nl && _wcsnicmp(over[j], over[i], nl) == 0;
        if (!later && over[i][nl] == L'=' && over[i][nl + 1]) wvec_append(&blk, over[i], (u32)wcslen(over[i]) + 1);
    }
    for (u32 i = 0; i < count; ++i) free(over[i]);
    free(over);
    wvec_push(&blk, 0);
    wvec_push(&blk, 0);
    return blk.data;
}

// ---- pipe threads -----------------------------------------------------------------------------------

namespace {
struct PipeReader {
    HANDLE pipe;
    Vec<char>* buf;
    void (*cb)(void* user, const char* data, u32 len);
    void* user;
    u64 max;                    // 0 = no limit; over it (or out of memory): *over = true, reading stops
    std::atomic<bool>* over;
    u32 keep;                   // != 0: keep at most this many bytes (head + "[...]" + latest tail), read on
    bool cut;
};
struct PipeWriter {
    HANDLE pipe;
    const u8* data;
    u64 size;
};
}  // namespace

void proc_append_capped(Vec<char>* b, bool* cut, const char* s, u32 n, u32 cap) {
    static const char mark[] = "\n[...]\n";
    const u32 ml = (u32)sizeof(mark) - 1;
    if (cap < 64) cap = 64;
    if (!*cut && b->count + n <= cap) {
        text_append(b, s, n);
        return;
    }
    const u32 head = cap / 2, tail_cap = cap - head - ml;
    if (!vec_reserve(b, cap + ml + 1)) return;
    if (!*cut) {
        // [head bytes][mark][what came after the head so far]
        if (b->count < head) {
            const u32 k = head - b->count < n ? head - b->count : n;
            memcpy(b->data + b->count, s, k);
            b->count += k;
            s += k;
            n -= k;
        }
        memmove(b->data + head + ml, b->data + head, b->count - head);
        memcpy(b->data + head, mark, ml);
        b->count += ml;
        *cut = true;
    }
    char* tail = b->data + head + ml;
    const u32 have = b->count - head - ml;
    if (n >= tail_cap) {
        memcpy(tail, s + (n - tail_cap), tail_cap);
        b->count = cap;
    } else {
        const u32 keep = have < tail_cap - n ? have : tail_cap - n;
        memmove(tail, tail + (have - keep), keep);
        memcpy(tail + keep, s, n);
        b->count = head + ml + keep + n;
    }
    b->data[b->count] = 0;
}

static DWORD WINAPI reader_thread(void* p) {
    PipeReader* r = (PipeReader*)p;
    char chunk[16384];
    DWORD got = 0;
    while (ReadFile(r->pipe, chunk, sizeof(chunk), &got, nullptr) && got) {
        if (r->keep) {
            proc_append_capped(r->buf, &r->cut, chunk, got, r->keep);
        } else if (!text_append(r->buf, chunk, got) && r->over) {
            r->over->store(true);       // out of memory / 4 GiB: missing output must not look complete
            break;
        }
        if (r->cb) r->cb(r->user, chunk, got);
        if (r->max && r->buf->count > r->max) {
            r->over->store(true);
            break;      // the caller kills the tree; a child blocked on a full pipe dies with it
        }
    }
    return 0;
}

static DWORD WINAPI writer_thread(void* p) {
    PipeWriter* w = (PipeWriter*)p;
    u64 off = 0;
    while (off < w->size) {
        const DWORD n = (DWORD)(w->size - off > (1u << 20) ? (1u << 20) : w->size - off);
        DWORD put = 0;
        if (!WriteFile(w->pipe, w->data + off, n, &put, nullptr) || !put) break;    // child closed stdin early
        off += put;
    }
    CloseHandle(w->pipe);
    return 0;
}

// ---- run --------------------------------------------------------------------------------------------

static void set_error(ProcResult* r, const char* what) {
    snprintf(r->error, sizeof(r->error), "%s (error %lu)", what, GetLastError());
}

bool proc_run(const ProcOpts* o, ProcResult* r) {
    *r = {};
    text_terminate(&r->out);
    text_terminate(&r->err);

    wchar_t* wexe = wide_dup(o->exe ? o->exe : "");
    wchar_t exe[MAX_PATH * 2];
    const bool found = wexe && find_exe_w(wexe, exe, ARRAY_COUNT(exe));
    free(wexe);
    if (!found) {
        not_found(o->exe, r->error, sizeof(r->error));
        return false;
    }

    Vec<wchar_t> cmd = {};
    proc_quote_arg(&cmd, exe);
    for (u32 i = 0; i < o->arg_count; ++i) {
        wchar_t* a = wide_dup(o->args[i] ? o->args[i] : "");
        if (!a) { vec_free(&cmd); snprintf(r->error, sizeof(r->error), "bad argument %u", i); return false; }
        proc_quote_arg(&cmd, a);
        free(a);
    }
    wchar_t* wcwd = o->cwd ? wide_dup(o->cwd) : nullptr;
    wchar_t* env = build_env(o->env, o->env_count);

    // Job: the child's whole tree dies with the job handle (cancel, timeout, our own exit). Daemons that ask for
    // breakaway (fsmonitor) may leave it.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }

    HANDLE out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr, in_r = nullptr, in_w = nullptr;
    PROCESS_INFORMATION pi = {};
    BOOL ok = FALSE;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = nullptr;
    const DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT |
                        (o->new_console ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW);
    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof(si);

    if (o->new_console) {
        ok = CreateProcessW(exe, cmd.data, nullptr, nullptr, FALSE, flags & ~EXTENDED_STARTUPINFO_PRESENT, env, wcwd,
                            &si.StartupInfo, &pi);
        if (!ok) set_error(r, "CreateProcess failed");
    } else {
        SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
        if (!CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&err_r, &err_w, &sa, 0) || !CreatePipe(&in_r, &in_w, &sa, 0)) {
            set_error(r, "CreatePipe failed");
        } else {
            // Only the child's ends are inheritable, and only they are passed (handle list): concurrent children never
            // inherit each other's pipes, which would keep a pipe open past its process and hang the reader.
            SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
            SIZE_T sz = 0;
            InitializeProcThreadAttributeList(nullptr, 1, 0, &sz);
            attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(sz);
            HANDLE inherit[3] = { out_w, err_w, in_r };
            if (attrs && InitializeProcThreadAttributeList(attrs, 1, 0, &sz) &&
                UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr)) {
                si.lpAttributeList = attrs;
                si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                si.StartupInfo.hStdOutput = out_w;
                si.StartupInfo.hStdError = err_w;
                si.StartupInfo.hStdInput = in_r;
                ok = CreateProcessW(exe, cmd.data, nullptr, nullptr, TRUE, flags, env, wcwd, &si.StartupInfo, &pi);
                if (!ok) set_error(r, "CreateProcess failed");
            } else {
                set_error(r, "attribute list failed");
            }
        }
        // Our copies of the child's ends: closed so EOF arrives when the child (tree) exits.
        if (out_w) CloseHandle(out_w);
        if (err_w) CloseHandle(err_w);
        if (in_r) CloseHandle(in_r);
    }
    if (attrs) { DeleteProcThreadAttributeList(attrs); free(attrs); }
    vec_free(&cmd);
    free(wcwd);
    free(env);

    if (!ok) {
        if (out_r) CloseHandle(out_r);
        if (err_r) CloseHandle(err_r);
        if (in_w) CloseHandle(in_w);
        if (job) CloseHandle(job);
        return false;
    }
    r->started = true;
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    std::atomic<bool> over{ false };
    PipeReader ro = { out_r, &r->out, nullptr, nullptr, o->max_stdout, &over, 0, false };
    // stderr is messages and progress: a server streaming "remote:" lines forever must not grow it without bound.
    PipeReader re = { err_r, &r->err, o->on_stderr, o->user, 0, nullptr, PROC_STDERR_KEEP, false };
    PipeWriter wi = { in_w, o->stdin_data, o->stdin_data ? o->stdin_size : 0 };
    HANDLE threads[3] = {};
    u32 nthreads = 0;
    if (!o->new_console) {
        threads[nthreads++] = CreateThread(nullptr, 64 * 1024, reader_thread, &ro, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        threads[nthreads++] = CreateThread(nullptr, 64 * 1024, reader_thread, &re, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (wi.size) threads[nthreads++] = CreateThread(nullptr, 64 * 1024, writer_thread, &wi, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        else CloseHandle(in_w);
    }

    const f64 start = timer_now();
    for (;;) {
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) break;
        if (o->cancel && o->cancel->load(std::memory_order_relaxed)) {
            r->cancelled = true;
            snprintf(r->error, sizeof(r->error), "cancelled");
            break;
        }
        if (o->timeout_ms && (timer_now() - start) * 1000.0 > o->timeout_ms) {
            r->timed_out = true;
            snprintf(r->error, sizeof(r->error), "timed out after %u ms", o->timeout_ms);
            break;
        }
        if (over.load()) break;
    }
    auto set_limited = [&]() {
        r->out_limited = true;
        if (o->max_stdout) snprintf(r->error, sizeof(r->error), "output larger than %llu bytes", (unsigned long long)o->max_stdout);
        else snprintf(r->error, sizeof(r->error), "output too large (out of memory)");
    };
    if (over.load()) set_limited();     // also when the child exited on its own after the reader stopped: output is missing
    if (r->cancelled || r->timed_out || r->out_limited) {
        if (job) TerminateJobObject(job, 1);
        else TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    // Pipes close when the last process holding them exits. A grandchild that outlives the child (and didn't break
    // away) still holds them: give it a moment, then end the tree.
    if (nthreads && WaitForMultipleObjects(nthreads, threads, TRUE, 3000) == WAIT_TIMEOUT) {
        if (job) TerminateJobObject(job, 1);
        WaitForMultipleObjects(nthreads, threads, TRUE, 5000);
    }
    // Still blocked: a process outside the job (one that broke away) holds the pipe. Cancel the pending I/O and wait
    // until every helper thread is gone - they use ro / re / wi on this stack and r's buffers, and closing a
    // synchronous pipe handle under a pending ReadFile can block forever. Cancel again on each round in case a thread
    // was between calls.
    for (;;) {
        bool alive = false;
        for (u32 i = 0; i < nthreads; ++i) {
            if (!threads[i] || WaitForSingleObject(threads[i], 0) != WAIT_TIMEOUT) continue;
            alive = true;
            CancelSynchronousIo(threads[i]);
        }
        if (!alive) break;
        WaitForMultipleObjects(nthreads, threads, TRUE, 200);
    }
    for (u32 i = 0; i < nthreads; ++i)
        if (threads[i]) CloseHandle(threads[i]);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    r->exit_code = code;
    CloseHandle(pi.hProcess);
    if (out_r) CloseHandle(out_r);
    if (err_r) CloseHandle(err_r);
    if (job) CloseHandle(job);
    text_terminate(&r->out);
    text_terminate(&r->err);
    if (!r->out_limited && over.load()) set_limited();      // the reader stopped after the poll loop ended
    return !r->cancelled && !r->timed_out && !r->out_limited && code == 0;
}

void proc_result_free(ProcResult* r) {
    vec_free(&r->out);
    vec_free(&r->err);
    *r = {};
}

bool proc_spawn(const ProcOpts* o, char* error, u32 cap) {
    if (cap) error[0] = 0;
    wchar_t* wexe = wide_dup(o->exe ? o->exe : "");
    wchar_t exe[MAX_PATH * 2];
    const bool found = wexe && find_exe_w(wexe, exe, ARRAY_COUNT(exe));
    free(wexe);
    if (!found) {
        not_found(o->exe, error, cap);
        return false;
    }
    Vec<wchar_t> cmd = {};
    proc_quote_arg(&cmd, exe);
    for (u32 i = 0; i < o->arg_count; ++i) {
        wchar_t* a = wide_dup(o->args[i] ? o->args[i] : "");
        if (!a) { vec_free(&cmd); snprintf(error, cap, "bad argument %u", i); return false; }
        proc_quote_arg(&cmd, a);
        free(a);
    }
    wchar_t* wcwd = o->cwd ? wide_dup(o->cwd) : nullptr;
    wchar_t* env = build_env(o->env, o->env_count);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    const DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_PROCESS_GROUP | (o->new_console ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW);
    const BOOL ok = CreateProcessW(exe, cmd.data, nullptr, nullptr, FALSE, flags, env, wcwd, &si, &pi);
    if (!ok) {
        char msg[64];
        snprintf(msg, sizeof(msg), "CreateProcess failed (error %lu)", GetLastError());
        snprintf(error, cap, "%s", msg);
    } else {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    vec_free(&cmd);
    free(wcwd);
    free(env);
    return ok != FALSE;
}

bool shell_open(const char* url_or_path) {
    wchar_t* w = wide_dup(url_or_path);
    if (!w) return false;
    const HINSTANCE h = ShellExecuteW(nullptr, L"open", w, nullptr, nullptr, SW_SHOWNORMAL);
    free(w);
    return (INT_PTR)h > 32;
}
