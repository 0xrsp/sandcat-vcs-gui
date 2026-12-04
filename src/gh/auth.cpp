#include "gh/auth.h"
#include "core/json.h"
#include "gh/gh.h"
#include "gh/remote_url.h"
#include "git/remote.h"
#include <stdio.h>
#include <string.h>

void gh_auth_free(GhAuthStatus* s) {
    vec_free(&s->accounts);
    vec_free(&s->text);
}

static const char* host_or_default(const char* host) { return host && host[0] ? host : "github.com"; }

static bool host_eq(const char* a, const char* b) { return _stricmp(a, b) == 0; }

// ---- JSON: {"hosts":{"github.com":[{"state":"success","active":true,"host":..,"login":..,"tokenSource":..,
//                                    "scopes":"gist, repo","gitProtocol":"https"}]}} (errors: "error": "...")

bool gh_auth_parse_json(const char* json, u32 len, GhAuthStatus* out, Err* err) {
    JsonDoc d = {};
    if (!json_parse(&d, json, len)) {
        err_set(err, "could not parse gh auth status output: %s", d.err);
        json_free(&d);
        return false;
    }
    const u32 hosts = json_get(&d, 0, "hosts");
    if (json_kind(&d, hosts) != JSON_OBJECT) {
        err_set(err, "unexpected gh auth status output (no \"hosts\")");
        json_free(&d);
        return false;
    }
    gh_text_add(&out->text, nullptr);
    for (u32 h = d.nodes.data[hosts].first; h != JSON_NONE; h = d.nodes.data[h].next) {
        if (json_kind(&d, h) != JSON_ARRAY) continue;
        for (u32 a = d.nodes.data[h].first; a != JSON_NONE; a = d.nodes.data[a].next) {
            if (json_kind(&d, a) != JSON_OBJECT) continue;
            GhAccount acc = {};
            const char* host = json_str(&d, json_get(&d, a, "host"));
            acc.host = gh_text_add(&out->text, host[0] ? host : json_key(&d, h));
            acc.login = gh_text_add(&out->text, json_str(&d, json_get(&d, a, "login")));
            acc.token_source = gh_text_add(&out->text, json_str(&d, json_get(&d, a, "tokenSource")));
            acc.scopes = gh_text_add(&out->text, json_str(&d, json_get(&d, a, "scopes")));
            acc.git_protocol = gh_text_add(&out->text, json_str(&d, json_get(&d, a, "gitProtocol")));
            acc.error = gh_text_add(&out->text, json_str(&d, json_get(&d, a, "error")));
            const char* state = json_str(&d, json_get(&d, a, "state"));
            acc.state = !strcmp(state, "success") ? GH_AUTH_OK : !strcmp(state, "timeout") ? GH_AUTH_TIMEOUT : GH_AUTH_ERROR;
            bool active = false;
            json_bool(&d, json_get(&d, a, "active"), &active);
            acc.active = active;
            vec_push(&out->accounts, acc);
        }
    }
    json_free(&d);
    return true;
}

// ---- text (gh without --json), current format:
//   github.com
//     ✓ Logged in to github.com account monalisa (keyring)
//     - Active account: true
//     - Git operations protocol: https
//     - Token: gho_****
//     - Token scopes: 'gist', 'read:org', 'repo'
//     X Failed to log in to ghe.example.com account bob (keyring)
//     - The token in keyring is invalid.
// older format: "✓ Logged in to github.com as monalisa (oauth_token)",
//               "✓ Git operations for github.com configured to use https protocol.", "✓ Token scopes: gist, repo"

static const char* after(const char* s, const char* prefix) {
    const char* p = strstr(s, prefix);
    return p ? p + strlen(prefix) : nullptr;
}

// "<host> account <login> (<source>)" / "<host> as <login> (<source>)" / "<host> using token (<source>)"
static void parse_account_line(const char* p, GhAuthStatus* out, GhAccount* acc) {
    const char* sp = strchr(p, ' ');
    acc->login = 0;
    if (sp) {
        const char* who = after(sp, " account ");
        if (!who) who = after(sp, " as ");
        if (who && *who != '(') {
            char login[128];
            u32 n = 0;
            while (who[n] && who[n] != ' ' && n + 1 < sizeof(login)) login[n] = who[n], ++n;
            login[n] = 0;
            acc->login = gh_text_add(&out->text, login);
        }
    }
    const char* open = strrchr(p, '(');
    const char* close = open ? strchr(open, ')') : nullptr;
    if (open && close && close - open > 1 && close - open < 64) {
        char src[64];
        memcpy(src, open + 1, (size_t)(close - open - 1));
        src[close - open - 1] = 0;
        acc->token_source = gh_text_add(&out->text, src);
    }
}

bool gh_auth_parse_text(const char* text, u32 len, GhAuthStatus* out, Err* err) {
    (void)err;
    gh_text_add(&out->text, nullptr);
    u32 host = 0;
    GhAccount* acc = nullptr;   // the account being described (index stays valid: re-fetched after pushes)
    u32 acc_index = 0xFFFFFFFFu;
    u32 pos = 0;
    while (pos < len) {
        u32 e = pos;
        while (e < len && text[e] != '\n') ++e;
        char line[1024];
        u32 n = e - pos < sizeof(line) - 1 ? e - pos : (u32)sizeof(line) - 1;
        memcpy(line, text + pos, n);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) --n;
        line[n] = 0;
        pos = e + 1;
        const char* t = line;
        while (*t == ' ' || *t == '\t') ++t;
        if (!*t) continue;
        if (t == line) {        // not indented: a host header (or "You are not logged into any GitHub hosts...")
            host = gh_valid_host(t) ? gh_text_add(&out->text, t) : 0;
            acc_index = 0xFFFFFFFFu;
            continue;
        }
        if (!host) continue;
        acc = acc_index < out->accounts.count ? &out->accounts.data[acc_index] : nullptr;
        const char* p;
        u8 state = 0xFF;
        if ((p = after(t, "Logged in to ")) != nullptr) state = GH_AUTH_OK;
        else if ((p = after(t, "Failed to log in to ")) != nullptr) state = GH_AUTH_ERROR;
        else if ((p = after(t, "Timeout trying to log in to ")) != nullptr) state = GH_AUTH_TIMEOUT;
        if (state != 0xFF) {
            GhAccount a = {};
            a.host = host;
            a.state = state;
            a.active = true;    // the old format has one account per host and no "Active account" line
            parse_account_line(p, out, &a);
            if (vec_push(&out->accounts, a)) acc_index = out->accounts.count - 1;
            continue;
        }
        if (!acc) continue;
        if ((p = after(t, "Active account: ")) != nullptr) {
            acc->active = !strncmp(p, "true", 4);
        } else if ((p = after(t, "Git operations protocol: ")) != nullptr) {
            acc->git_protocol = gh_text_add(&out->text, p);
        } else if ((p = after(t, "configured to use ")) != nullptr) {
            char proto[32];
            u32 k = 0;
            while (p[k] && p[k] != ' ' && k + 1 < sizeof(proto)) proto[k] = p[k], ++k;
            proto[k] = 0;
            acc->git_protocol = gh_text_add(&out->text, proto);
        } else if ((p = after(t, "Token scopes: ")) != nullptr) {
            char scopes[512];
            u32 k = 0;
            for (; *p && k + 1 < sizeof(scopes); ++p)
                if (*p != '\'') scopes[k++] = *p;
            scopes[k] = 0;
            acc->scopes = gh_text_add(&out->text, scopes);
        } else if (after(t, "Token: ")) {
            // never kept
        } else if (acc->state != GH_AUTH_OK && !acc->error) {
            p = t;
            if (p[0] == '-' && p[1] == ' ') p += 2;
            acc->error = gh_text_add(&out->text, p);
        }
    }
    return true;
}

static bool run_status(const char* host, bool json, std::atomic<bool>* cancel, ProcResult* r) {
    const char* args[6] = { "auth", "status" };
    u32 n = 2;
    if (json) { args[n++] = "--json"; args[n++] = "hosts"; }
    if (host && host[0]) { args[n++] = "--hostname"; args[n++] = host; }
    GhRun g = {};
    g.args = args;
    g.arg_count = n;
    g.cancel = cancel;
    g.timeout_ms = 30000;
    return gh_run(&g, r);
}

bool gh_auth_status(const char* host, std::atomic<bool>* cancel, GhAuthStatus* out, Err* err) {
    *out = {};
    if (host && host[0] && !gh_valid_host(host)) {
        err_set(err, "invalid host name: %s", host);
        return false;
    }
    ProcResult r;
    if (run_status(host, true, cancel, &r)) {
        const bool ok = gh_auth_parse_json(r.out.data, r.out.count, out, err);
        proc_result_free(&r);
        return ok;
    }
    const bool no_json = r.started && !r.cancelled && !r.timed_out && r.err.count && strstr(r.err.data, "unknown flag");
    if (!no_json) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    // Older gh: text on stdout and / or stderr, exit code 1 when any account has a problem or none is signed in.
    run_status(host, false, cancel, &r);
    if (!r.started || r.cancelled || r.timed_out) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    gh_auth_parse_text(r.out.data, r.out.count, out, err);
    gh_auth_parse_text(r.err.data, r.err.count, out, err);
    const bool none = r.err.count && strstr(r.err.data, "not logged in");
    if (r.exit_code != 0 && !out->accounts.count && !none) {
        gh_err(err, &r);
        proc_result_free(&r);
        gh_auth_free(out);
        return false;
    }
    proc_result_free(&r);
    return true;
}

const GhAccount* gh_auth_active(const GhAuthStatus* s, const char* host) {
    host = host_or_default(host);
    for (u32 i = 0; i < s->accounts.count; ++i) {
        const GhAccount* a = &s->accounts.data[i];
        if (a->active && a->state == GH_AUTH_OK && host_eq(gh_auth_str(s, a->host), host)) return a;
    }
    return nullptr;
}

bool gh_auth_knows_host(const GhAuthStatus* s, const char* host) {
    host = host_or_default(host);
    for (u32 i = 0; i < s->accounts.count; ++i)
        if (host_eq(gh_auth_str(s, s->accounts.data[i].host), host)) return true;
    return false;
}

bool gh_auth_is_gh_url(const GhAuthStatus* s, const char* url, char* host_out, u32 host_cap) {
    GhRemoteUrl u;
    if (host_out && host_cap) host_out[0] = 0;
    if (!gh_remote_url_parse(url, &u)) return false;
    if (host_out) gh_copy(host_out, host_cap, u.host);
    return !strcmp(u.host, "github.com") || (s && gh_auth_knows_host(s, u.host));
}

bool gh_auth_for_url(const GhAuthStatus* status, const char* url, char* host_out, u32 host_cap, char* helper_out,
                     u32 helper_cap) {
    if (host_out && host_cap) host_out[0] = 0;
    if (helper_out && helper_cap) helper_out[0] = 0;
    GhRemoteUrl u;
    if (!host_out || !helper_out || !gh_remote_url_parse(url, &u) || u.kind != GH_URL_HTTPS) return false;
    if (u.port && u.port != 443) return false;      // credential.https://<host>.helper only matches the default port
    GhAuthStatus own = {};
    if (!status) {
        if (!gh_auth_status(u.host, nullptr, &own, nullptr)) return false;
        status = &own;
    }
    const bool signed_in = gh_auth_active(status, u.host) != nullptr;
    gh_auth_free(&own);
    if (!signed_in || strlen(u.host) >= host_cap || !gh_git_credential(helper_out, helper_cap)) {
        helper_out[0] = 0;
        return false;
    }
    gh_copy(host_out, host_cap, u.host);
    return true;
}

bool gh_auth_for_url(const GhAuthStatus* status, const char* url, GhCredBuf* buf, GitRemoteAuth* auth) {
    auth->cred_host = auth->cred_helper = nullptr;
    if (!gh_auth_for_url(status, url, buf->host, sizeof(buf->host), buf->helper, sizeof(buf->helper))) return false;
    auth->cred_host = buf->host;
    auth->cred_helper = buf->helper;
    return true;
}

bool gh_auth_login(const char* host, std::atomic<bool>* cancel, GhAuthStatus* out, Err* err) {
    *out = {};
    host = host_or_default(host);
    if (!gh_valid_host(host)) {
        err_set(err, "invalid host name: %s", host);
        return false;
    }
    const char* args[] = { "auth", "login", "--web", "--git-protocol", "https", "--hostname", host };
    GhRun g = {};
    g.args = args;
    g.arg_count = (u32)ARRAY_COUNT(args);
    g.cancel = cancel;
    g.new_console = true;
    ProcResult r;
    gh_run(&g, &r);
    if (!r.started || r.cancelled) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const u32 code = r.exit_code;
    proc_result_free(&r);
    if (!gh_auth_status(host, cancel, out, err)) return false;
    if (gh_auth_active(out, host)) return true;
    err_set(err, "Not signed in to %s (gh auth login exited with code %u).", host, code);
    return false;
}
