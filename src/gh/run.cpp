#include "gh/gh.h"
#include <stdio.h>
#include <string.h>

GhEnv g_gh;

bool gh_env_init(const char* exe_override) {
    g_gh = {};
    const char* want = exe_override && exe_override[0] ? exe_override : "gh";
    if (!proc_find_exe(want, g_gh.exe, sizeof(g_gh.exe))) {
        snprintf(g_gh.error, sizeof(g_gh.error), "GitHub CLI (gh) was not found (%s). Install it from https://cli.github.com or set its path in Options.", want);
        return false;
    }
    const char* args[] = { "--version" };
    GhRun g = {};
    g.args = args;
    g.arg_count = 1;
    ProcResult r;
    const bool ran = gh_run(&g, &r);
    // "gh version 2.103.3 (2026-10-26)"
    const char* v = ran ? strstr(r.out.data, "version ") : nullptr;
    if (!v || sscanf(v + 8, "%u.%u.%u", &g_gh.version[0], &g_gh.version[1], &g_gh.version[2]) < 2) {
        snprintf(g_gh.error, sizeof(g_gh.error), "could not run %s --version", g_gh.exe);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    g_gh.ok = true;
    return true;
}

bool gh_run(const GhRun* g, ProcResult* r) {
    char host_env[300] = {};
    const char* env[8] = { "GH_PROMPT_DISABLED=1", "GH_NO_UPDATE_NOTIFIER=1", "NO_COLOR=1", "GH_PAGER=cat", "CLICOLOR=0",
                           "GH_SPINNER_DISABLED=1" };
    u32 envc = 6;
    if (g->host && g->host[0]) {
        snprintf(host_env, sizeof(host_env), "GH_HOST=%s", g->host);
        env[envc++] = host_env;
    }
    ProcOpts o = {};
    o.exe = g_gh.exe[0] ? g_gh.exe : "gh";
    o.args = g->args;
    o.arg_count = g->arg_count;
    o.cwd = g->cwd;
    o.env = env;
    o.env_count = envc;
    o.stdin_data = g->stdin_data;
    o.stdin_size = g->stdin_size;
    o.cancel = g->cancel;
    o.timeout_ms = g->timeout_ms ? g->timeout_ms : 60000;
    return proc_run(&o, r);
}

bool gh_git_credential(char* out, u32 cap) {
    if (!g_gh.ok || !cap) return false;
    // Git runs helpers starting with '!' through its shell: forward slashes and quotes keep a path with spaces intact.
    char path[1024];
    strncpy_s(path, g_gh.exe, _TRUNCATE);
    for (char* p = path; *p; ++p)
        if (*p == '\\') *p = '/';
    const int n = snprintf(out, cap, "!\"%s\" auth git-credential", path);
    return n > 0 && (u32)n < cap;
}

void gh_err(Err* err, const ProcResult* r) {
    if (err) gh_error_text(r, err->msg, sizeof(err->msg));
}

void gh_error_text(const ProcResult* r, char* out, u32 cap) {
    if (!cap) return;
    const char* src = r->err.count ? r->err.data : r->error;
    u32 len = (u32)strlen(src);
    while (len && (src[len - 1] == '\n' || src[len - 1] == '\r' || src[len - 1] == ' ')) --len;
    if (!len && r->started) {
        snprintf(out, cap, "gh exited with code %u", r->exit_code);
        return;
    }
    const u32 take = len < cap ? len : cap - 1;
    memcpy(out, src, take);
    out[take] = 0;
}
