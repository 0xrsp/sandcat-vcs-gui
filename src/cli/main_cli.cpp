// lw-gh-cli entry: `lw-gh-cli <command> [args]`, commands from the CLI_CMD registry (cli/cli.h).
#include "cli/cli.h"
#include "core/file.h"
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- output filter --------------------------------------------------------------------------------------------------
// Commit messages, author / branch / file names and remote text are printed as they are: an ESC / OSC / C1 sequence
// in them would drive the user's terminal (set the clipboard, spoof links or the title). While a command runs,
// stdout / stderr go through a pipe whose reader thread replaces control characters (except tab / newline) with '?'
// and writes newlines as CRLF (what text mode did).
namespace {
struct OutFilter {
    int fd;             // 1 / 2
    int saved;          // the original target, dup'ed
    HANDLE rd;
    HANDLE dst;
    HANDLE thread;
};
OutFilter g_out[2];

bool write_all(HANDLE h, const u8* p, u32 n) {
    while (n) {
        DWORD w = 0;
        if (!WriteFile(h, p, n, &w, nullptr) || !w) return false;
        p += w;
        n -= w;
    }
    return true;
}

DWORD WINAPI filter_thread(void* arg) {
    OutFilter* f = (OutFilter*)arg;
    static thread_local u8 in[8192], out[2 * 8192 + 4];
    bool lead_c2 = false;       // a UTF-8 lead byte 0xC2 at the end of the last chunk (C1 controls are C2 80..9F)
    bool ok = true;
    DWORD n = 0;
    while (ReadFile(f->rd, in, sizeof(in), &n, nullptr) && n) {
        u32 o = 0;
        for (DWORD i = 0; i < n; ++i) {
            const u8 b = in[i];
            if (lead_c2) {
                lead_c2 = false;
                if (b >= 0x80 && b <= 0x9F) {
                    out[o++] = '?';
                    continue;
                }
                out[o++] = 0xC2;
            }
            if (b == 0xC2) lead_c2 = true;
            else if (b == '\n') out[o++] = '\r', out[o++] = '\n';
            else if ((b < 0x20 && b != '\t') || b == 0x7F) out[o++] = '?';
            else out[o++] = b;
        }
        if (ok) ok = write_all(f->dst, out, o);     // keep draining even when the target went away
    }
    if (lead_c2 && ok) write_all(f->dst, (const u8*)"\xC2", 1);
    return 0;
}

void out_filter_begin() {
    for (int i = 0; i < 2; ++i) {
        OutFilter* f = &g_out[i];
        *f = {};
        f->fd = i ? 2 : 1;
        FILE* stream = i ? stderr : stdout;
        if (_get_osfhandle(f->fd) == -1) continue;      // no stdout / stderr at all
        const bool console = GetFileType((HANDLE)_get_osfhandle(f->fd)) == FILE_TYPE_CHAR;
        HANDLE wr = nullptr;
        if (!CreatePipe(&f->rd, &wr, nullptr, 0)) continue;
        const int wfd = _open_osfhandle((intptr_t)wr, _O_BINARY | _O_WRONLY);
        f->saved = wfd >= 0 ? _dup(f->fd) : -1;
        if (wfd < 0 || f->saved < 0) {
            if (wfd >= 0) _close(wfd);
            else CloseHandle(wr);
            CloseHandle(f->rd);
            *f = {};
            continue;
        }
        f->dst = (HANDLE)_get_osfhandle(f->saved);
        f->thread = CreateThread(nullptr, 0, filter_thread, f, 0, nullptr);
        fflush(stream);
        if (!f->thread || _dup2(wfd, f->fd) != 0) {
            _close(wfd);        // the thread (if any) sees end of file
            if (f->thread) WaitForSingleObject(f->thread, INFINITE), CloseHandle(f->thread);
            CloseHandle(f->rd);
            _close(f->saved);
            *f = {};
            continue;
        }
        _close(wfd);
        if (console) setvbuf(stream, nullptr, _IONBF, 0);      // interactive: show output as it comes
    }
}

void out_filter_end() {
    fflush(stdout);
    fflush(stderr);
    for (int i = 0; i < 2; ++i) {
        OutFilter* f = &g_out[i];
        if (!f->thread) continue;
        _dup2(f->saved, f->fd);     // closes the pipe's write end: the thread drains and ends
        WaitForSingleObject(f->thread, INFINITE);
        CloseHandle(f->thread);
        CloseHandle(f->rd);
        _close(f->saved);
        *f = {};
    }
}
}  // namespace

static int usage() {
    printf("lw-gh-cli <command> [args]\n\ncommands:\n");
    for (const CliCmd* c = cli_commands(); c; c = c->next) printf("  %-16s %s\n", c->name, c->help);
    printf("\n`lw-gh-cli help <command>` shows its arguments.\n");
    return 1;
}

int wmain(int argc, wchar_t** wargv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);     // never the current directory (often a repository)
    SetDllDirectoryW(L"");
    SetConsoleOutputCP(CP_UTF8);
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    for (int i = 0; i < argc; ++i) {
        const u32 cap = (u32)wcslen(wargv[i]) * 3 + 1;
        argv[i] = (char*)malloc(cap);
        utf8_from_wide(argv[i], cap, wargv[i]);
    }
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "help") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
        if (argc < 3) return usage();
        const CliCmd* c = cli_find(argv[2]);
        if (!c) return cli_fail("unknown command '%s'", argv[2]);
        printf("lw-gh-cli %s %s\n  %s\n", c->name, c->usage, c->help);
        return 0;
    }
    const CliCmd* c = cli_find(argv[1]);
    if (!c) {
        cli_fail("unknown command '%s'", argv[1]);
        return usage();
    }
    out_filter_begin();
    const int rc = c->fn(argc - 2, argv + 2);
    out_filter_end();
    return rc;
}
