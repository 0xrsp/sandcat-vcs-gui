#pragma once
// Child processes (git.exe, gh.exe): run one to completion with captured stdout / stderr, optional stdin bytes,
// extra environment, live stderr streaming (progress), cancellation and a timeout. No console window is ever
// shown (CREATE_NO_WINDOW). Every child runs in a job object, so cancelling kills its whole tree (ssh, credential
// helpers, hooks) and a crash of this process takes the children with it.
// Strings are UTF-8 at this API; conversion to UTF-16 and Windows argument quoting happen inside.
#include "core/vec.h"
#include <atomic>

struct ProcOpts {
    const char* exe;                    // full path, or a bare name searched on PATH (proc_find_exe)
    const char* const* args;            // argv[1..], UTF-8, quoted here (never pass pre-quoted strings)
    u32 arg_count;
    const char* cwd;                    // null = inherit
    const char* const* env;             // "NAME=value" entries added to / overriding the inherited environment;
    u32 env_count;                      // "NAME=" removes NAME
    const u8* stdin_data;               // written to the child's stdin, then stdin is closed (null: closed at once)
    u64 stdin_size;
    // Called from a reader thread with each stderr chunk as it arrives (progress lines end in '\r' or '\n').
    // The chunk is also kept in ProcResult.err.
    void (*on_stderr)(void* user, const char* data, u32 len);
    void* user;
    std::atomic<bool>* cancel;          // set from any thread: the process tree is killed, result.cancelled = true
    u32 timeout_ms;                     // 0 = none; on expiry the tree is killed, result.timed_out = true
    bool new_console;                   // interactive tools (gh auth login): own visible console, no capture
    u64 max_stdout;                     // 0 = no limit; once stdout passes this many bytes reading stops and the
                                        // tree is killed: result.out_limited = true, out keeps what was read
};

struct ProcResult {
    Vec<char> out;                      // stdout bytes, NUL-terminated (count excludes the NUL)
    Vec<char> err;                      // stderr bytes, NUL-terminated
    u32 exit_code;
    bool started;                       // false: CreateProcess failed (message in error)
    bool cancelled;
    bool timed_out;
    char error[256];                    // why it didn't start / was stopped; empty otherwise
    bool out_limited;                   // stopped because stdout passed ProcOpts.max_stdout
};

// Runs the process and waits for it. True when it started and exited with code 0 (not cancelled / timed out).
bool proc_run(const ProcOpts* o, ProcResult* r);
void proc_result_free(ProcResult* r);
// Searches PATH (and PATHEXT) for `name` ("git", "gh.exe", or an absolute path that must exist). UTF-8 out.
bool proc_find_exe(const char* name, char* out, u32 cap);
// Appends `arg` to a command line with Windows (CommandLineToArgvW / MSVC CRT) quoting rules. Exposed for tests.
void proc_quote_arg(Vec<wchar_t>* cmdline, const wchar_t* arg);
// stderr is kept up to this many bytes: the first half, "[...]", then the latest output (git's "fatal:" comes last).
constexpr u32 PROC_STDERR_KEEP = 8u << 20;
// Appends s to b keeping at most `cap` bytes that way (*cut: the marker is in place). Exposed for tests.
void proc_append_capped(Vec<char>* b, bool* cut, const char* s, u32 n, u32 cap);
// Opens a URL or file with the shell (browser, Explorer); true on success. Callers check what they open
// (core/pathsafe.h: url_web_safe, path_abs_safe, path_opens_as_program).
bool shell_open(const char* url_or_path);
// Starts a detached process (editor, terminal) and returns at once: no wait, no capture, no job (it outlives us).
// Uses exe (PATH search as proc_run), args, cwd, env and new_console (own visible console; else console programs
// get no window); stdin / callbacks / cancel / timeout are ignored. On failure the reason goes to `error`.
bool proc_spawn(const ProcOpts* o, char* error, u32 cap);
