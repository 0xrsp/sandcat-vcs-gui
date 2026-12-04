#include "gh/pulls.h"
#include "core/json.h"
#include "gh/gh.h"
#include "gh/remote_url.h"
#include <stdio.h>
#include <string.h>

static const char* field(const JsonDoc* d, u32 obj, const char* key) { return json_str(d, json_get(d, obj, key)); }

bool gh_pulls_parse(const char* json, u32 len, GhPull* out, Err* err) {
    *out = {};
    JsonDoc d = {};
    if (!json_parse(&d, json, len) || json_kind(&d, 0) != JSON_ARRAY) {
        err_set(err, "could not parse the pull requests: %s", d.err[0] ? d.err : "not an array");
        json_free(&d);
        return false;
    }
    for (u32 o = d.nodes.data[0].first; o != JSON_NONE; o = d.nodes.data[o].next) {
        if (json_kind(&d, o) != JSON_OBJECT) continue;
        u64 number = 0;
        if (!json_u64(&d, json_get(&d, o, "number"), &number) || !number) continue;
        out->found = true;
        out->number = number;
        bool draft = false;
        json_bool(&d, json_get(&d, o, "draft"), &draft);
        out->draft = draft;
        gh_copy(out->title, sizeof(out->title), field(&d, o, "title"));
        gh_copy(out->html_url, sizeof(out->html_url), field(&d, o, "html_url"));
        const u32 base = json_get(&d, o, "base");
        gh_copy(out->base_ref, sizeof(out->base_ref), field(&d, base, "ref"));
        gh_copy(out->base_owner, sizeof(out->base_owner), field(&d, json_get(&d, base, "user"), "login"));
        const u32 head = json_get(&d, o, "head");
        gh_copy(out->head_ref, sizeof(out->head_ref), field(&d, head, "ref"));
        gh_copy(out->head_owner, sizeof(out->head_owner), field(&d, json_get(&d, head, "user"), "login"));
        break;
    }
    json_free(&d);
    return true;
}

bool gh_pull_for_branch(const char* host, const char* owner, const char* name, const char* head_owner,
                        const char* branch, std::atomic<bool>* cancel, GhPull* out, Err* err) {
    *out = {};
    if (host && host[0] && !gh_valid_host(host)) {
        err_set(err, "invalid host name: %s", host);
        return false;
    }
    if (!head_owner || !head_owner[0]) head_owner = owner;
    if (!gh_valid_owner(owner) || !gh_valid_name(name) || !gh_valid_owner(head_owner)) {
        err_set(err, "invalid repository: %s/%s (head owner %s)", owner ? owner : "", name ? name : "", head_owner ? head_owner : "");
        return false;
    }
    char ebranch[1024];
    if (!branch || !branch[0] || !gh_url_encode(branch, false, ebranch, sizeof(ebranch))) {
        err_set(err, "invalid branch name");
        return false;
    }
    char path[1400];
    snprintf(path, sizeof(path), "repos/%s/%s/pulls?head=%s:%s&state=open&per_page=10", owner, name, head_owner, ebranch);
    GhApiCall c = {};
    c.host = host;
    c.path = path;
    c.cancel = cancel;
    ProcResult r;
    if (!gh_api(&c, &r, nullptr)) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = gh_pulls_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}
