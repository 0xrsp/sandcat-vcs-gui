#pragma once
// lw-gh-cli: a dev / test front end over the git and gh layers (no GUI). Every command is one function that
// self-registers with CLI_CMD in its own src/cli/cmd_<area>.cpp; main_cli.cpp dispatches by name and `help` lists
// them. Output is plain text (one record per line) or JSON with --json.
//
//     CLI_CMD(cmd_status, "status", "<repo> [--json]", "Working tree status (porcelain v2)") {
//         ...; return 0;      // process exit code
//     }
#include "core/types.h"

struct CliCmd {
    const char* name;
    const char* usage;
    const char* help;
    int (*fn)(int argc, char** argv);   // argv: UTF-8 arguments after the command name
    CliCmd* next;
};
void cli_register(CliCmd* c);
CliCmd* cli_commands();                 // registration order
const CliCmd* cli_find(const char* name);

struct CliAutoReg {
    CliAutoReg(CliCmd* c) { cli_register(c); }
};
#define CLI_CMD(fn_name, name, usage, help)                             \
    static int fn_name(int argc, char** argv);                          \
    static CliCmd fn_name##_desc = { name, usage, help, fn_name, nullptr }; \
    static CliAutoReg fn_name##_auto(&fn_name##_desc);                  \
    static int fn_name(int argc, char** argv)

// Argument helpers: flag present ("--json"), value after a flag ("--limit 20"), i-th positional (skipping flags
// and their values listed in `valued`, a null-terminated list such as { "--limit", nullptr }).
bool cli_flag(int argc, char** argv, const char* flag);
const char* cli_value(int argc, char** argv, const char* flag);
const char* cli_positional(int argc, char** argv, u32 index, const char* const* valued = nullptr);

// Prints a UTF-8 error line to stderr ("error: ...") and returns 1 (use: return cli_fail("..."))
int cli_fail(const char* fmt, ...) PRINTF_FMT(1, 2);
// Makes sure git (and, when need_gh, gh) is available; prints the reason and returns false otherwise.
bool cli_need_tools(bool need_gh);
