#include "gh/gh.h"
#include "core/text.h"
#include "gh/remote_url.h"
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
    const char* env[8] = { "GH_NO_UPDATE_NOTIFIER=1", "NO_COLOR=1", "GH_PAGER=cat", "CLICOLOR=0", "GH_SPINNER_DISABLED=1" };
    u32 envc = 5;
    // An interactive login needs prompts ("Press Enter to open github.com in your browser"); without them gh only
    // prints the URL.
    if (!g->new_console) env[envc++] = "GH_PROMPT_DISABLED=1";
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
    o.timeout_ms = g->timeout_ms ? g->timeout_ms : g->new_console ? 0 : 60000;
    o.new_console = g->new_console;
    o.max_stdout = g->new_console ? 0 : g->max_stdout;
    o.flags = PROC_BREAKAWAY_OK | PROC_JOB_OPTIONAL;     // git fsmonitor daemons may leave the tree
    return proc_run(&o, r);
}

bool gh_git_credential(char* out, u32 cap) {
    if (!g_gh.ok || !cap) return false;
    return gh_credential_helper_for(g_gh.exe, out, cap);
}

bool gh_credential_helper_for(const char* exe, char* out, u32 cap) {
    if (!cap) return false;
    out[0] = 0;
    // Git runs helpers starting with '!' through its shell (sh): the path goes in single quotes, where nothing ($,
    // backticks, backslashes) is special; a quote in the path becomes '\''. Forward slashes for sh.
    u32 n = 0;
    auto put = [&](const char* s) {
        for (; *s; ++s) {
            if (n + 1 >= cap) return false;
            out[n++] = *s;
        }
        return true;
    };
    bool ok = put("!'");
    for (const char* p = exe; ok && *p; ++p) {
        const char c = *p;
        if ((u8)c < 0x20) return false;
        if (c == '\'') ok = put("'\\''");
        else if (c == '\\') ok = put("/");
        else {
            const char s[2] = { c, 0 };
            ok = put(s);
        }
    }
    ok = ok && put("' auth git-credential");
    if (!ok) {
        out[0] = 0;
        return false;
    }
    out[n] = 0;
    return true;
}

void gh_err(Err* err, const ProcResult* r) {
    if (err) gh_error_text(r, err->msg, sizeof(err->msg));
}

void gh_error_text(const ProcResult* r, char* out, u32 cap) {
    if (!cap) return;
    const char* src = r->err.count && !r->out_limited ? r->err.data : r->error;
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

// ---- gh api helpers ----

bool gh_api(const GhApiCall* c, ProcResult* r, u32* http_status) {
    if (http_status) *http_status = 0;
    const char* args[12];
    u32 n = 0;
    args[n++] = "api";
    if (c->host && c->host[0]) { args[n++] = "--hostname"; args[n++] = c->host; }
    if (c->method && c->method[0]) { args[n++] = "--method"; args[n++] = c->method; }
    if (c->paginate) args[n++] = "--paginate";
    if (c->body) { args[n++] = "--input"; args[n++] = "-"; }
    args[n++] = c->path ? c->path : "";
    GhRun g = {};
    g.args = args;
    g.arg_count = n;
    g.stdin_data = c->body;
    g.stdin_size = c->body ? c->body_size : 0;
    g.cancel = c->cancel;
    g.timeout_ms = c->timeout_ms ? c->timeout_ms : c->paginate ? 180000 : 60000;
    g.max_stdout = c->max_stdout ? c->max_stdout : c->paginate ? GH_API_MAX_PAGINATED : GH_API_MAX_BYTES;
    g.host = c->host;
    // Values that become arguments / GH_HOST: a host by GitHub's rules, a plain method word, a path that isn't an
    // option and has no control characters.
    bool valid = c->path && c->path[0] && c->path[0] != '-' && (!c->host || !c->host[0] || gh_valid_host(c->host));
    for (const char* p = c->path; valid && *p; ++p) valid = (u8)*p >= 0x20 && *p != 0x7F;
    for (const char* p = c->method; valid && p && *p; ++p) valid = *p >= 'A' && *p <= 'Z';
    if (!valid) {
        *r = {};
        snprintf(r->error, sizeof(r->error), "invalid API path, host or method");
        return false;
    }
    const bool ok = gh_run(&g, r);
    if (!ok && http_status) *http_status = gh_http_status(r);
    return ok;
}

u32 gh_http_status(const ProcResult* r) {
    if (!r->err.count || !r->err.data) return 0;
    u32 status = 0;
    for (const char* p = r->err.data; (p = strstr(p, "(HTTP ")) != nullptr; p += 6) {
        const char* d = p + 6;
        u32 v = 0, digits = 0;
        while (digits < 3 && *d >= '0' && *d <= '9') v = v * 10 + (u32)(*d++ - '0'), ++digits;
        if (digits == 3 && *d == ')') status = v;
    }
    return status;
}

static bool json_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool gh_json_next_value(const char* t, u32 len, u32* pos, u32* start, u32* end) {
    u32 p = *pos;
    while (p < len && json_ws(t[p])) ++p;
    if (p >= len) {
        *pos = len;
        return false;
    }
    *start = p;
    const char c = t[p];
    if (c == '[' || c == '{') {
        u32 depth = 0;
        bool in_str = false;
        while (p < len) {
            const char x = t[p++];
            if (in_str) {
                if (x == '\\') ++p;
                else if (x == '"') in_str = false;
            } else if (x == '"') {
                in_str = true;
            } else if (x == '[' || x == '{') {
                ++depth;
            } else if ((x == ']' || x == '}') && --depth == 0) {
                break;
            }
        }
    } else if (c == '"') {
        ++p;
        while (p < len) {
            const char x = t[p++];
            if (x == '\\') ++p;
            else if (x == '"') break;
        }
    } else {
        ++p;
        while (p < len && !json_ws(t[p]) && t[p] != '[' && t[p] != '{' && t[p] != '"') ++p;
    }
    if (p > len) p = len;
    *end = p;
    *pos = p;
    return true;
}

u32 gh_text_add(Vec<char>* text, const char* s) { return text_add(text, s, s ? (u32)strnlen(s, 1u << 20) : 0); }

void gh_copy(char* dst, u32 cap, const char* src) { text_copy_str(dst, cap, src); }

static bool digits_at(const char* s, u32 n, i32* out) {
    i32 v = 0;
    for (u32 i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

i64 gh_parse_time(const char* s) {
    if (!s || strnlen(s, 20) < 19) return 0;
    i32 y, mo, d, h, mi, se;
    if (!digits_at(s, 4, &y) || s[4] != '-' || !digits_at(s + 5, 2, &mo) || s[7] != '-' || !digits_at(s + 8, 2, &d) ||
        (s[10] != 'T' && s[10] != ' ') || !digits_at(s + 11, 2, &h) || s[13] != ':' || !digits_at(s + 14, 2, &mi) ||
        s[16] != ':' || !digits_at(s + 17, 2, &se))
        return 0;
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return 0;
    const char* p = s + 19;
    if (*p == '.')
        for (++p; *p >= '0' && *p <= '9'; ++p) {}
    i64 offset = 0;
    if (*p == '+' || *p == '-') {
        i32 oh, om;
        if (!digits_at(p + 1, 2, &oh) || p[3] != ':' || !digits_at(p + 4, 2, &om)) return 0;
        offset = (i64)(oh * 3600 + om * 60) * (*p == '-' ? -1 : 1);
    } else if (*p != 'Z' && *p != 0) {
        return 0;
    }
    // Days from civil (Howard Hinnant).
    const i32 yy = y - (mo <= 2);
    const i32 era = yy / 400;
    const i32 yoe = yy - era * 400;
    const i32 doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const i32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const i64 days = (i64)era * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + se - offset;
}
