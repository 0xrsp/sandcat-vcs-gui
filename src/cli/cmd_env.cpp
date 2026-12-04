#include "cli/cli.h"
#include "gh/gh.h"
#include "git/git.h"
#include <stdio.h>

CLI_CMD(cmd_env, "env", "", "Show the git and gh executables found and their versions") {
    const bool git_ok = git_env_init(nullptr);
    if (git_ok) printf("git  %s  %u.%u.%u\n", g_git.exe, g_git.version[0], g_git.version[1], g_git.version[2]);
    else printf("git  missing: %s\n", g_git.error);
    const bool gh_ok = gh_env_init(nullptr);
    if (gh_ok) printf("gh   %s  %u.%u.%u\n", g_gh.exe, g_gh.version[0], g_gh.version[1], g_gh.version[2]);
    else printf("gh   missing: %s\n", g_gh.error);
    return git_ok ? 0 : 1;
}
