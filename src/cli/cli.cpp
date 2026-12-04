#include "cli/cli.h"
#include "gh/gh.h"
#include "git/git.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static CliCmd* s_first;
static CliCmd* s_last;

void cli_register(CliCmd* c) {
    c->next = nullptr;
    if (s_last) s_last->next = c;
    else s_first = c;
    s_last = c;
}

CliCmd* cli_commands() { return s_first; }

const CliCmd* cli_find(const char* name) {
    for (CliCmd* c = s_first; c; c = c->next)
        if (!strcmp(c->name, name)) return c;
    return nullptr;
}

bool cli_flag(int argc, char** argv, const char* flag) {
    for (int i = 0; i < argc; ++i)
        if (!strcmp(argv[i], flag)) return true;
    return false;
}

const char* cli_value(int argc, char** argv, const char* flag) {
    for (int i = 0; i + 1 < argc; ++i)
        if (!strcmp(argv[i], flag)) return argv[i + 1];
    return nullptr;
}

const char* cli_positional(int argc, char** argv, u32 index, const char* const* valued) {
    u32 n = 0;
    for (int i = 0; i < argc; ++i) {
        if (argv[i][0] == '-' && argv[i][1] == '-') {
            for (const char* const* v = valued; v && *v; ++v)
                if (!strcmp(*v, argv[i])) { ++i; break; }
            continue;
        }
        if (n++ == index) return argv[i];
    }
    return nullptr;
}

int cli_fail(const char* fmt, ...) {
    fputs("error: ", stderr);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 1;
}

bool cli_need_tools(bool need_gh) {
    if (!g_git.ok && !git_env_init(nullptr)) {
        cli_fail("%s", g_git.error);
        return false;
    }
    if (need_gh && !g_gh.ok && !gh_env_init(nullptr)) {
        cli_fail("%s", g_gh.error);
        return false;
    }
    return true;
}
