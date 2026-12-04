// lw-gh-cli entry: `lw-gh-cli <command> [args]`, commands from the CLI_CMD registry (cli/cli.h).
#include "cli/cli.h"
#include "core/file.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int usage() {
    printf("lw-gh-cli <command> [args]\n\ncommands:\n");
    for (const CliCmd* c = cli_commands(); c; c = c->next) printf("  %-16s %s\n", c->name, c->help);
    printf("\n`lw-gh-cli help <command>` shows its arguments.\n");
    return 1;
}

int wmain(int argc, wchar_t** wargv) {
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
    const int rc = c->fn(argc - 2, argv + 2);
    fflush(stdout);
    return rc;
}
