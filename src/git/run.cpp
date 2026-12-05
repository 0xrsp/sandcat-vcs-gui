#include "git/git.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GitEnv g_git;

bool git_env_init(const char* exe_override) {
    g_git = {};
    const char* want = exe_override && exe_override[0] ? exe_override : "git";
    if (!proc_find_exe(want, g_git.exe, sizeof(g_git.exe))) {
        snprintf(g_git.error, sizeof(g_git.error), "git was not found (%s). Install Git for Windows or set its path in Options.", want);
        return false;
    }
    const char* args[] = { "--version" };
    ProcResult r;
    const bool ran = git_simple(nullptr, args, 1, &r);
    // "git version 2.56.1.windows.1"
    const char* v = ran ? strstr(r.out.data, "version ") : nullptr;
    if (!v || sscanf(v + 8, "%u.%u.%u", &g_git.version[0], &g_git.version[1], &g_git.version[2]) < 2) {
        snprintf(g_git.error, sizeof(g_git.error), "could not run %s --version", g_git.exe);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    const bool new_enough = g_git.version[0] > GIT_MIN_MAJOR ||
                            (g_git.version[0] == GIT_MIN_MAJOR && g_git.version[1] >= GIT_MIN_MINOR);
    if (!new_enough) {
        snprintf(g_git.error, sizeof(g_git.error), "git %u.%u.%u is too old (need %u.%u or newer)", g_git.version[0],
                 g_git.version[1], g_git.version[2], GIT_MIN_MAJOR, GIT_MIN_MINOR);
        return false;
    }
    g_git.ok = true;
    return true;
}

bool git_cred_host_ok(const char* host) {
    if (!host || !host[0] || host[0] == '-' || host[0] == '.') return false;
    u32 n = 0;
    for (const char* p = host; *p; ++p, ++n) {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == ':'))
            return false;
    }
    return n <= 253;
}

bool git_run(const GitRun* g, ProcResult* r) {
    static const char* fixed_args[] = {
        "-c", "core.quotepath=false",
        "-c", "color.ui=false",
        "-c", "core.editor=:",
        "-c", "advice.detachedHead=false",
    };
    // The second group is cleared: inherited from the environment we were started in (a git hook, an alias, a shell
    // inside another repository) they would point every call at another repository / index / object store or change
    // how paths and diffs are read. Callers' env entries come later and win (GIT_LITERAL_PATHSPECS=1).
    static const char* fixed_env[] = {
        "GIT_TERMINAL_PROMPT=0", "GIT_OPTIONAL_LOCKS=0", "GIT_PAGER=cat", "PAGER=cat", "GIT_EDITOR=:",
        "GIT_SEQUENCE_EDITOR=:", "LC_ALL=C", "LANGUAGE=C", "GIT_ASKPASS=", "SSH_ASKPASS=",
        "GIT_DIR=", "GIT_WORK_TREE=", "GIT_INDEX_FILE=", "GIT_OBJECT_DIRECTORY=", "GIT_ALTERNATE_OBJECT_DIRECTORIES=",
        "GIT_COMMON_DIR=", "GIT_NAMESPACE=", "GIT_PREFIX=", "GIT_SHALLOW_FILE=", "GIT_GRAFT_FILE=",
        "GIT_REPLACE_REF_BASE=", "GIT_QUARANTINE_PATH=", "GIT_CONFIG=", "GIT_EXTERNAL_DIFF=", "GIT_DIFF_OPTS=",
        "GIT_LITERAL_PATHSPECS=", "GIT_GLOB_PATHSPECS=", "GIT_NOGLOB_PATHSPECS=", "GIT_ICASE_PATHSPECS=",
        "GIT_REFLOG_ACTION=",
    };
    char cred_reset[300] = {}, cred_set[1400] = {};
    const u32 n_fixed = ARRAY_COUNT(fixed_args);
    const u32 n_cred = g->cred_host && g->cred_helper ? 4 : 0;
    if (n_cred) {
        // The host lands inside a config key and the helper is run by git's shell: refuse anything unexpected, and
        // never a cut key (it would configure some other key).
        bool ok = git_cred_host_ok(g->cred_host) && !strpbrk(g->cred_helper, "\r\n");
        ok = ok && (u32)snprintf(cred_reset, sizeof(cred_reset), "credential.https://%s.helper=", g->cred_host) < sizeof(cred_reset);
        ok = ok && (u32)snprintf(cred_set, sizeof(cred_set), "credential.https://%s.helper=%s", g->cred_host, g->cred_helper) < sizeof(cred_set);
        if (!ok) {
            *r = {};
            snprintf(r->error, sizeof(r->error), "invalid credential host or helper");
            return false;
        }
    }
    const u32 argc = n_fixed + n_cred + g->arg_count;
    const char** args = (const char**)malloc(sizeof(char*) * (argc ? argc : 1));
    const u32 envc = ARRAY_COUNT(fixed_env) + g->env_count;
    const char** env = (const char**)malloc(sizeof(char*) * envc);
    if (!args || !env) {
        free(args);
        free(env);
        *r = {};
        snprintf(r->error, sizeof(r->error), "out of memory");
        return false;
    }
    u32 n = 0;
    for (u32 i = 0; i < n_fixed; ++i) args[n++] = fixed_args[i];
    if (n_cred) {
        args[n++] = "-c";
        args[n++] = cred_reset;
        args[n++] = "-c";
        args[n++] = cred_set;
    }
    for (u32 i = 0; i < g->arg_count; ++i) args[n++] = g->args[i];
    u32 e = 0;
    for (u32 i = 0; i < ARRAY_COUNT(fixed_env); ++i) env[e++] = fixed_env[i];
    for (u32 i = 0; i < g->env_count; ++i) env[e++] = g->env[i];

    ProcOpts o = {};
    o.exe = g_git.exe[0] ? g_git.exe : "git";
    o.args = args;
    o.arg_count = n;
    o.cwd = g->cwd;
    o.env = env;
    o.env_count = e;
    o.stdin_data = g->stdin_data;
    o.stdin_size = g->stdin_size;
    o.on_stderr = g->on_stderr;
    o.user = g->user;
    o.cancel = g->cancel;
    o.timeout_ms = g->timeout_ms;
    o.max_stdout = g->max_stdout;
    o.flags = PROC_BREAKAWAY_OK | PROC_JOB_OPTIONAL;     // git fsmonitor daemons may leave the tree
    const bool ok = proc_run(&o, r);
    free(args);
    free(env);
    return ok;
}

bool git_simple(const char* cwd, const char* const* args, u32 arg_count, ProcResult* r) {
    GitRun g = {};
    g.cwd = cwd;
    g.args = args;
    g.arg_count = arg_count;
    return git_run(&g, r);
}

bool git_out_line(const char* cwd, const char* const* args, u32 arg_count, char* out, u32 cap, Err* err) {
    if (cap) out[0] = 0;
    ProcResult r;
    if (!git_simple(cwd, args, arg_count, &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    u32 len = r.out.count;
    while (len && (r.out.data[len - 1] == '\n' || r.out.data[len - 1] == '\r' || r.out.data[len - 1] == ' ' ||
                   r.out.data[len - 1] == '\t'))
        --len;
    const bool ok = len && len < cap;
    if (ok) {
        memcpy(out, r.out.data, len);
        out[len] = 0;
    } else {
        err_set(err, len ? "git %s: output too long (%u bytes)" : "git %s printed nothing", arg_count ? args[0] : "", len);
    }
    proc_result_free(&r);
    return ok;
}

void git_err(Err* err, const ProcResult* r) {
    if (err) git_error_text(r, err->msg, sizeof(err->msg));
}

static bool starts_with(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

void git_error_text(const ProcResult* r, char* out, u32 cap) {
    if (!cap) return;
    out[0] = 0;
    u32 n = 0;
    auto put = [&](const char* s, u32 len) {
        while (len && (s[len - 1] == '\r' || s[len - 1] == '\n' || s[len - 1] == ' ')) --len;
        if (!len) return;
        if (n && n + 1 < cap) out[n++] = '\n';
        u32 take = n + len < cap ? len : cap - 1 - n;
        while (take && take < len && ((u8)s[take] & 0xC0) == 0x80) --take;    // don't cut a UTF-8 sequence
        memcpy(out + n, s, take);
        n += take;
        out[n] = 0;
    };
    // Stopped by us for its output size: git's partial output is not a message.
    if (r->out_limited) {
        put(r->error, (u32)strlen(r->error));
        return;
    }
    const char* err = r->err.data ? r->err.data : "";
    // Pass 1: fatal / error lines only.
    for (const char* line = err; *line;) {
        const char* end = line;
        while (*end && *end != '\n') ++end;
        if (starts_with(line, "fatal: ") || starts_with(line, "error: ")) put(line, (u32)(end - line));
        line = *end ? end + 1 : end;
    }
    if (!n) {
        // Pass 2: all of stderr minus progress lines (they end in '\r'), else stdout (merge conflicts report there).
        for (const char* line = err; *line;) {
            const char* end = line;
            while (*end && *end != '\n' && *end != '\r') ++end;
            if (*end != '\r') put(line, (u32)(end - line));
            line = *end ? end + 1 : end;
        }
    }
    if (!n && r->out.data) {
        u32 len = r->out.count;
        if (len > 2000) {
            len = 2000;
            while (len && ((u8)r->out.data[len] & 0xC0) == 0x80) --len;     // don't cut a UTF-8 sequence
        }
        put(r->out.data, len);
    }
    if (!n) put(r->error, (u32)strlen(r->error));
    if (!n && r->started) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "git exited with code %u", r->exit_code);
        put(tmp, (u32)strlen(tmp));
    }
}
