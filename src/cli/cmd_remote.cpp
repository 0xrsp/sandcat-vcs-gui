// Network commands: fetch, pull, push, clone, remote. Also defines the helpers the other network-using commands
// (cmd_branch.cpp, cmd_tag.cpp) declare locally: cli_git_net_init, cli_git_progress_end.
#include "cli/cli.h"
#include "gh/gh.h"
#include "git/git.h"
#include "git/remote.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

// ---- shared network helpers ----

static std::atomic<bool> s_cancel;
static std::atomic<bool> s_progress_shown;
static char s_cred_host[256];
static char s_cred_helper[1200];
static GitRemoteAuth s_auth;

static BOOL WINAPI on_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        s_cancel.store(true);
        return TRUE;        // git's process tree is killed by the runner; we exit normally
    }
    return FALSE;
}

static void print_progress(void*, f32 fraction, const char* text) {
    s_progress_shown.store(true);
    if (fraction >= 0.0f) fprintf(stderr, "\r[%3d%%] %-72.72s", (int)(fraction * 100.0f + 0.5f), text);
    else fprintf(stderr, "\r[    ] %-72.72s", text);
    fflush(stderr);
}

// Host of an https URL ("https://user@host:443/o/r.git" -> "host"); false for other schemes.
static bool https_host(const char* url, char* host, u32 cap) {
    const char* p = nullptr;
    if (!_strnicmp(url, "https://", 8)) p = url + 8;
    if (!p) return false;
    const char* end = p;
    while (*end && *end != '/') ++end;
    const char* at = p;
    for (const char* q = p; q < end; ++q)
        if (*q == '@') at = q + 1;
    const char* colon = at;
    while (colon < end && *colon != ':') ++colon;
    const u32 n = (u32)(colon - at);
    if (!n || n >= cap) return false;
    memcpy(host, at, n);
    host[n] = 0;
    return true;
}

// Network options for a CLI command: live progress on stderr (unless --quiet), Ctrl+C cancels, and for https remotes
// on github.com / *.ghe.com the gh credential helper (unless --no-gh). remote_or_url: a remote name of repo, or a URL.
void cli_git_net_init(GitNetOpts* net, int argc, char** argv, const char* repo, const char* remote_or_url) {
    *net = {};
    s_cancel.store(false);
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    net->cancel = &s_cancel;
    if (!cli_flag(argc, argv, "--quiet")) net->progress = print_progress;
    if (cli_flag(argc, argv, "--no-gh") || !remote_or_url) return;
    char url[2048] = {};
    if (strstr(remote_or_url, "://")) {
        strncpy_s(url, remote_or_url, _TRUNCATE);
    } else if (repo && git_arg_ok(remote_or_url)) {
        const char* args[] = { "remote", "get-url", "--", remote_or_url };
        ProcResult r;
        if (git_simple(repo, args, ARRAY_COUNT(args), &r)) {
            u32 len = r.out.count < sizeof(url) ? r.out.count : 0;
            while (len && (r.out.data[len - 1] == '\n' || r.out.data[len - 1] == '\r')) --len;
            memcpy(url, r.out.data, len);
            url[len] = 0;
        }
        proc_result_free(&r);
    }
    if (!https_host(url, s_cred_host, sizeof(s_cred_host))) return;
    const u32 hl = (u32)strlen(s_cred_host);
    const bool github = !_stricmp(s_cred_host, "github.com") || (hl > 8 && !_stricmp(s_cred_host + hl - 8, ".ghe.com"));
    if (!github || (!g_gh.ok && !gh_env_init(nullptr))) return;
    if (!gh_git_credential(s_cred_helper, sizeof(s_cred_helper))) return;
    s_auth.cred_host = s_cred_host;
    s_auth.cred_helper = s_cred_helper;
    net->auth = &s_auth;
}

// Ends the progress line (if one was printed).
void cli_git_progress_end() {
    if (s_progress_shown.exchange(false)) fputc('\n', stderr);
}

// Prints a failed operation's message + kind; returns the exit code.
static int net_fail(const char* what, const GitOpResult& res, const Err& err) {
    cli_git_progress_end();
    cli_fail("%s failed [%s]: %s", what, git_fail_name(res.fail), err.msg);
    if (res.fail == GF_AUTH) fprintf(stderr, "hint: sign in with `gh auth login` (or check your git credentials)\n");
    if (res.fail == GF_DIVERGED) fprintf(stderr, "hint: pull with --merge or --rebase\n");
    if (res.fail == GF_REJECTED) fprintf(stderr, "hint: pull first, or push with --force-with-lease\n");
    return 1;
}

static int net_ok(const char* what, const GitOpResult& res) {
    cli_git_progress_end();
    printf("%s: %s\n", what, git_outcome_name(res.outcome));
    if (res.outcome == GO_CONFLICTS) printf("resolve the conflicts, then run `continue` (or `abort`)\n");
    return 0;
}

// ---- commands ----

static const char* const k_valued[] = { "--to", "--branch", nullptr };

CLI_CMD(cmd_fetch, "fetch", "<repo> [<remote> | --all] [--prune] [--tags | --no-tags] [--quiet] [--no-gh]",
        "Fetch from a remote (or all) with progress") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: fetch <repo> [<remote>|--all] [--prune] [--tags|--no-tags]");
    if (!cli_need_tools(false)) return 1;
    GitFetchOpts o = {};
    o.remote = cli_positional(argc, argv, 1);
    o.all = cli_flag(argc, argv, "--all");
    o.prune = cli_flag(argc, argv, "--prune");
    o.tags = cli_flag(argc, argv, "--tags") ? GFT_ALL : cli_flag(argc, argv, "--no-tags") ? GFT_NONE : GFT_DEFAULT;
    GitNetOpts net;
    cli_git_net_init(&net, argc, argv, repo, o.all ? nullptr : o.remote ? o.remote : "origin");
    GitOpResult res = {};
    Err err = {};
    if (!git_fetch(repo, &o, &net, &res, &err)) return net_fail("fetch", res, err);
    return net_ok("fetch", res);
}

CLI_CMD(cmd_pull, "pull", "<repo> [<remote> [<branch>]] [--ff-only | --merge | --rebase] [--quiet] [--no-gh]",
        "Pull (honours pull.rebase / pull.ff unless a mode is given)") {
    const char* repo = cli_positional(argc, argv, 0);
    if (!repo) return cli_fail("usage: pull <repo> [<remote> [<branch>]] [--ff-only|--merge|--rebase]");
    if (!cli_need_tools(false)) return 1;
    GitPullOpts o = {};
    o.remote = cli_positional(argc, argv, 1);
    o.branch = cli_positional(argc, argv, 2);
    o.mode = cli_flag(argc, argv, "--ff-only") ? GPULL_FF_ONLY
           : cli_flag(argc, argv, "--merge")   ? GPULL_MERGE
           : cli_flag(argc, argv, "--rebase")  ? GPULL_REBASE
                                               : GPULL_CONFIG;
    GitNetOpts net;
    cli_git_net_init(&net, argc, argv, repo, o.remote ? o.remote : "origin");
    GitOpResult res = {};
    Err err = {};
    if (!git_pull(repo, &o, &net, &res, &err)) return net_fail("pull", res, err);
    return net_ok("pull", res);
}

CLI_CMD(cmd_push, "push",
        "<repo> [<remote>] [<branch>] [--to <remote-branch>] [--set-upstream] [--force-with-lease[=<sha>]] "
        "[--follow-tags] [--quiet] [--no-gh]",
        "Push a branch (default: the current one to origin)") {
    const char* repo = cli_positional(argc, argv, 0, k_valued);
    if (!repo) return cli_fail("usage: push <repo> [<remote>] [<branch>] [options]");
    if (!cli_need_tools(false)) return 1;
    GitPushOpts o = {};
    o.remote = cli_positional(argc, argv, 1, k_valued);
    if (!o.remote) o.remote = "origin";
    o.branch = cli_positional(argc, argv, 2, k_valued);
    o.remote_branch = cli_value(argc, argv, "--to");
    o.set_upstream = cli_flag(argc, argv, "--set-upstream");
    o.follow_tags = cli_flag(argc, argv, "--follow-tags");
    for (int i = 0; i < argc; ++i) {
        if (!strcmp(argv[i], "--force-with-lease")) o.force_with_lease = true;
        if (!strncmp(argv[i], "--force-with-lease=", 19)) {
            o.force_with_lease = true;
            o.lease_sha = argv[i] + 19;
        }
    }
    GitNetOpts net;
    cli_git_net_init(&net, argc, argv, repo, o.remote);
    GitOpResult res = {};
    Err err = {};
    if (!git_push(repo, &o, &net, &res, &err)) return net_fail("push", res, err);
    return net_ok("push", res);
}

CLI_CMD(cmd_clone, "clone", "<url> <dir> [--branch <name>] [--recurse-submodules] [--quiet] [--no-gh]",
        "Clone a repository into a directory (removed again if the clone fails or is cancelled)") {
    const char* url = cli_positional(argc, argv, 0, k_valued);
    const char* dir = cli_positional(argc, argv, 1, k_valued);
    if (!url || !dir) return cli_fail("usage: clone <url> <dir> [--branch <name>] [--recurse-submodules]");
    if (!cli_need_tools(false)) return 1;
    char full[MAX_PATH * 3];
    wchar_t w[MAX_PATH], fw[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, MAX_PATH);
    if (!GetFullPathNameW(w, MAX_PATH, fw, nullptr)) return cli_fail("bad directory '%s'", dir);
    WideCharToMultiByte(CP_UTF8, 0, fw, -1, full, sizeof(full), nullptr, nullptr);
    GitCloneOpts o = {};
    o.url = url;
    o.dir = full;
    o.branch = cli_value(argc, argv, "--branch");
    o.recurse_submodules = cli_flag(argc, argv, "--recurse-submodules");
    GitNetOpts net;
    cli_git_net_init(&net, argc, argv, nullptr, url);
    GitOpResult res = {};
    Err err = {};
    if (!git_clone(&o, &net, &res, &err)) return net_fail("clone", res, err);
    return net_ok("clone", res);
}

CLI_CMD(cmd_remote, "remote", "<repo> add <name> <url> | remove <name> | rename <old> <new> | set-url <name> <url> [--push]",
        "Add / remove / rename a remote or change its URL") {
    const char* repo = cli_positional(argc, argv, 0);
    const char* sub = cli_positional(argc, argv, 1);
    const char* a = cli_positional(argc, argv, 2);
    const char* b = cli_positional(argc, argv, 3);
    if (!repo || !sub || !a) return cli_fail("usage: remote <repo> add|remove|rename|set-url ...");
    if (!cli_need_tools(false)) return 1;
    GitOpResult res = {};
    Err err = {};
    bool ok;
    if (!strcmp(sub, "add") && b) ok = git_remote_add(repo, a, b, &res, &err);
    else if (!strcmp(sub, "remove")) ok = git_remote_remove(repo, a, &res, &err);
    else if (!strcmp(sub, "rename") && b) ok = git_remote_rename(repo, a, b, &res, &err);
    else if (!strcmp(sub, "set-url") && b) ok = git_remote_set_url(repo, a, b, cli_flag(argc, argv, "--push"), &res, &err);
    else return cli_fail("usage: remote <repo> add <name> <url> | remove <name> | rename <old> <new> | set-url <name> <url> [--push]");
    if (!ok) return cli_fail("remote %s failed [%s]: %s", sub, git_fail_name(res.fail), err.msg);
    printf("remote %s: done\n", sub);
    return 0;
}
