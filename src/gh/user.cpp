#include "gh/user.h"
#include "core/json.h"
#include "gh/gh.h"
#include "gh/remote_url.h"
#include <stdio.h>
#include <string.h>

bool gh_user_parse(const char* json, u32 len, GhUser* out, Err* err) {
    *out = {};
    JsonDoc d = {};
    if (!json_parse(&d, json, len) || json_kind(&d, 0) != JSON_OBJECT) {
        err_set(err, "could not parse the GitHub user: %s", d.err[0] ? d.err : "not an object");
        json_free(&d);
        return false;
    }
    json_u64(&d, json_get(&d, 0, "id"), &out->id);
    gh_copy(out->login, sizeof(out->login), json_str(&d, json_get(&d, 0, "login")));
    gh_copy(out->name, sizeof(out->name), json_str(&d, json_get(&d, 0, "name")));
    gh_copy(out->email, sizeof(out->email), json_str(&d, json_get(&d, 0, "email")));
    gh_copy(out->html_url, sizeof(out->html_url), json_str(&d, json_get(&d, 0, "html_url")));
    json_free(&d);
    if (!out->login[0]) {
        err_set(err, "the GitHub user has no login");
        return false;
    }
    return true;
}

bool gh_user_get(const char* host, std::atomic<bool>* cancel, GhUser* out, Err* err) {
    *out = {};
    if (host && host[0] && !gh_valid_host(host)) {
        err_set(err, "invalid host name: %s", host);
        return false;
    }
    GhApiCall c = {};
    c.host = host;
    c.path = "user";
    c.cancel = cancel;
    ProcResult r;
    if (!gh_api(&c, &r, nullptr)) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = gh_user_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}

bool gh_user_noreply_email(const GhUser* u, const char* host, char* out, u32 cap) {
    if (!cap) return false;
    out[0] = 0;
    if (!u->id || !gh_valid_owner(u->login)) return false;
    const char* h = host && host[0] ? host : "github.com";
    if (!gh_valid_host(h) || strchr(h, ':')) return false;
    const int n = snprintf(out, cap, "%llu+%s@users.noreply.%s", (unsigned long long)u->id, u->login, h);
    if (n <= 0 || (u32)n >= cap) {
        out[0] = 0;
        return false;
    }
    return true;
}
