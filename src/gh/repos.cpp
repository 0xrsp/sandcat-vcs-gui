#include "gh/repos.h"
#include "core/json.h"
#include "core/timer.h"
#include "gh/gh.h"
#include "gh/remote_url.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

void gh_repo_list_free(GhRepoList* l) {
    vec_free(&l->repos);
    vec_free(&l->text);
}

void gh_org_list_free(GhOrgList* l) {
    vec_free(&l->logins);
    vec_free(&l->text);
}

static const char* field(const JsonDoc* d, u32 obj, const char* key) { return json_str(d, json_get(d, obj, key)); }

static bool flag(const JsonDoc* d, u32 obj, const char* key) {
    bool v = false;
    json_bool(d, json_get(d, obj, key), &v);
    return v;
}

static bool check_host(const char* host, Err* err) {
    if (host && host[0] && !gh_valid_host(host)) {
        err_set(err, "invalid host name: %s", host);
        return false;
    }
    return true;
}

static bool check_repo(const char* owner, const char* name, Err* err) {
    if (!gh_valid_owner(owner) || !gh_valid_name(name)) {
        err_set(err, "invalid repository name: %s/%s", owner ? owner : "", name ? name : "");
        return false;
    }
    return true;
}

// Calls fn(doc, element) for every element of every top-level array in `json` (pages back to back; an array of
// arrays from --slurp is flattened one level). Objects at the top level are an error (GitHub's error bodies).
template <class Fn> static bool for_each_element(const char* json, u32 len, const char* what, Err* err, Fn fn) {
    u32 pos = 0, s, e;
    JsonDoc d = {};
    bool ok = true;
    while (ok && gh_json_next_value(json, len, &pos, &s, &e)) {
        if (!json_parse(&d, json + s, e - s)) {
            err_set(err, "could not parse %s: %s", what, d.err);
            ok = false;
            break;
        }
        if (json_kind(&d, 0) != JSON_ARRAY) {
            const char* msg = field(&d, 0, "message");
            err_set(err, "unexpected response for %s%s%s", what, msg[0] ? ": " : "", msg);
            ok = false;
            break;
        }
        for (u32 c = d.nodes.data[0].first; c != JSON_NONE; c = d.nodes.data[c].next) {
            if (json_kind(&d, c) == JSON_ARRAY) {
                for (u32 g = d.nodes.data[c].first; g != JSON_NONE; g = d.nodes.data[g].next) fn(&d, g);
            } else {
                fn(&d, c);
            }
        }
    }
    json_free(&d);
    return ok;
}

// ---- list ----

bool gh_repos_parse(const char* json, u32 len, GhRepoList* out, Err* err) {
    gh_text_add(&out->text, nullptr);
    return for_each_element(json, len, "the repository list", err, [&](const JsonDoc* d, u32 o) {
        if (json_kind(d, o) != JSON_OBJECT) return;
        GhRepo r = {};
        r.full_name = gh_text_add(&out->text, field(d, o, "full_name"));
        r.owner = gh_text_add(&out->text, field(d, json_get(d, o, "owner"), "login"));
        r.name = gh_text_add(&out->text, field(d, o, "name"));
        if (!r.full_name && !r.name) return;
        r.description = gh_text_add(&out->text, field(d, o, "description"));
        r.clone_url = gh_text_add(&out->text, field(d, o, "clone_url"));
        r.ssh_url = gh_text_add(&out->text, field(d, o, "ssh_url"));
        r.html_url = gh_text_add(&out->text, field(d, o, "html_url"));
        r.default_branch = gh_text_add(&out->text, field(d, o, "default_branch"));
        r.pushed_at = gh_text_add(&out->text, field(d, o, "pushed_at"));
        r.pushed_unix = gh_parse_time(field(d, o, "pushed_at"));
        r.is_private = flag(d, o, "private");
        r.fork = flag(d, o, "fork");
        r.archived = flag(d, o, "archived");
        vec_push(&out->repos, r);
    });
}

bool gh_repos_list(const char* host, u32 limit, std::atomic<bool>* cancel, GhRepoList* out, Err* err) {
    *out = {};
    if (!check_host(host, err)) return false;
    char path[200];
    const bool one_page = limit && limit <= 100;
    snprintf(path, sizeof(path), "user/repos?per_page=%u&affiliation=owner,collaborator,organization_member&sort=pushed",
             one_page ? limit : 100);
    GhApiCall c = {};
    c.host = host;
    c.path = path;
    c.paginate = !one_page;
    c.cancel = cancel;
    ProcResult r;
    if (!gh_api(&c, &r, nullptr)) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = gh_repos_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    if (!ok) {
        gh_repo_list_free(out);
        return false;
    }
    if (limit && out->repos.count > limit) out->repos.count = limit;
    return true;
}

// ---- one repository ----

static void parse_ref(const JsonDoc* d, u32 o, GhRepoRef* ref) {
    gh_copy(ref->full_name, sizeof(ref->full_name), field(d, o, "full_name"));
    gh_copy(ref->owner, sizeof(ref->owner), field(d, json_get(d, o, "owner"), "login"));
    gh_copy(ref->name, sizeof(ref->name), field(d, o, "name"));
    gh_copy(ref->clone_url, sizeof(ref->clone_url), field(d, o, "clone_url"));
    gh_copy(ref->ssh_url, sizeof(ref->ssh_url), field(d, o, "ssh_url"));
    gh_copy(ref->html_url, sizeof(ref->html_url), field(d, o, "html_url"));
    gh_copy(ref->default_branch, sizeof(ref->default_branch), field(d, o, "default_branch"));
}

bool gh_repo_info_parse(const char* json, u32 len, GhRepoInfo* out, Err* err) {
    *out = {};
    JsonDoc d = {};
    if (!json_parse(&d, json, len) || json_kind(&d, 0) != JSON_OBJECT) {
        err_set(err, "could not parse the repository: %s", d.err[0] ? d.err : "not an object");
        json_free(&d);
        return false;
    }
    parse_ref(&d, 0, &out->repo);
    const u32 parent = json_get(&d, 0, "parent");
    if (json_kind(&d, parent) == JSON_OBJECT) {
        parse_ref(&d, parent, &out->parent);
        out->has_parent = out->parent.full_name[0] != 0;
    }
    gh_copy(out->description, sizeof(out->description), field(&d, 0, "description"));
    out->fork = flag(&d, 0, "fork");
    out->is_private = flag(&d, 0, "private");
    out->archived = flag(&d, 0, "archived");
    const char* vis = field(&d, 0, "visibility");
    bool priv;
    if (vis[0]) gh_copy(out->visibility, sizeof(out->visibility), vis);
    else if (json_bool(&d, json_get(&d, 0, "private"), &priv)) gh_copy(out->visibility, sizeof(out->visibility), priv ? "private" : "public");
    const u32 perms = json_get(&d, 0, "permissions");
    out->perm_admin = flag(&d, perms, "admin");
    out->perm_push = flag(&d, perms, "push");
    out->perm_pull = flag(&d, perms, "pull");
    json_free(&d);
    if (!out->repo.full_name[0] && !out->repo.name[0]) {
        err_set(err, "the repository response has no name");
        return false;
    }
    return true;
}

static bool get_repo(const char* host, const char* owner, const char* name, std::atomic<bool>* cancel, GhRepoInfo* out,
                     u32* http_status, Err* err) {
    char path[300];
    snprintf(path, sizeof(path), "repos/%s/%s", owner, name);
    GhApiCall c = {};
    c.host = host;
    c.path = path;
    c.cancel = cancel;
    ProcResult r;
    if (!gh_api(&c, &r, http_status)) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = gh_repo_info_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}

bool gh_repo_info(const char* host, const char* owner, const char* name, std::atomic<bool>* cancel, GhRepoInfo* out,
                  Err* err) {
    *out = {};
    if (!check_host(host, err) || !check_repo(owner, name, err)) return false;
    return get_repo(host, owner, name, cancel, out, nullptr, err);
}

// ---- organizations ----

bool gh_orgs_parse(const char* json, u32 len, GhOrgList* out, Err* err) {
    gh_text_add(&out->text, nullptr);
    return for_each_element(json, len, "the organization list", err, [&](const JsonDoc* d, u32 o) {
        const u32 login = gh_text_add(&out->text, field(d, o, "login"));
        if (login) vec_push(&out->logins, login);
    });
}

bool gh_orgs_list(const char* host, std::atomic<bool>* cancel, GhOrgList* out, Err* err) {
    *out = {};
    if (!check_host(host, err)) return false;
    GhApiCall c = {};
    c.host = host;
    c.path = "user/orgs?per_page=100";
    c.paginate = true;
    c.cancel = cancel;
    ProcResult r;
    if (!gh_api(&c, &r, nullptr)) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = gh_orgs_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    if (!ok) gh_org_list_free(out);
    return ok;
}

// ---- writes ----

void gh_repo_create_body(const char* name, const char* description, bool is_private, Vec<char>* out) {
    JsonWriter w;
    jw_init(&w, out);
    jw_obj_begin(&w);
    jw_key(&w, "name");
    jw_str(&w, name ? name : "");
    if (description && description[0]) {
        jw_key(&w, "description");
        jw_str(&w, description);
    }
    jw_key(&w, "private");
    jw_bool(&w, is_private);
    jw_key(&w, "auto_init");
    jw_bool(&w, false);
    jw_obj_end(&w);
}

static bool post(const char* host, const char* path, const Vec<char>* body, std::atomic<bool>* cancel, GhRepoInfo* out,
                 Err* err) {
    GhApiCall c = {};
    c.host = host;
    c.method = "POST";
    c.path = path;
    c.body = (const u8*)body->data;
    c.body_size = body->count;
    c.cancel = cancel;
    ProcResult r;
    if (!gh_api(&c, &r, nullptr)) {
        gh_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = gh_repo_info_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}

bool gh_repo_create(const char* host, const char* org, const char* name, const char* description, bool is_private,
                    std::atomic<bool>* cancel, GhRepoInfo* out, Err* err) {
    *out = {};
    if (!check_host(host, err)) return false;
    if (!gh_valid_name(name)) {
        err_set(err, "invalid repository name: %s", name ? name : "");
        return false;
    }
    if (org && org[0] && !gh_valid_owner(org)) {
        err_set(err, "invalid organization name: %s", org);
        return false;
    }
    char path[200];
    if (org && org[0]) snprintf(path, sizeof(path), "orgs/%s/repos", org);
    else snprintf(path, sizeof(path), "user/repos");
    Vec<char> body = {};
    gh_repo_create_body(name, description, is_private, &body);
    const bool ok = post(host, path, &body, cancel, out, err);
    vec_free(&body);
    return ok;
}

// Sleeps ms in small steps; false when cancelled.
static bool nap(u32 ms, std::atomic<bool>* cancel) {
    for (u32 t = 0; t < ms; t += 100) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return false;
        Sleep(100);
    }
    return !(cancel && cancel->load(std::memory_order_relaxed));
}

bool gh_repo_fork(const char* host, const char* owner, const char* name, const char* org, u32 timeout_ms,
                  std::atomic<bool>* cancel, GhRepoInfo* out, Err* err) {
    *out = {};
    if (!check_host(host, err) || !check_repo(owner, name, err)) return false;
    if (org && org[0] && !gh_valid_owner(org)) {
        err_set(err, "invalid organization name: %s", org);
        return false;
    }
    char path[300];
    snprintf(path, sizeof(path), "repos/%s/%s/forks", owner, name);
    Vec<char> body = {};
    JsonWriter w;
    jw_init(&w, &body);
    jw_obj_begin(&w);
    if (org && org[0]) {
        jw_key(&w, "organization");
        jw_str(&w, org);
    }
    jw_obj_end(&w);
    GhRepoInfo created;
    const bool ok = post(host, path, &body, cancel, &created, err);
    vec_free(&body);
    if (!ok) return false;
    if (!gh_valid_owner(created.repo.owner) || !gh_valid_name(created.repo.name)) {
        err_set(err, "the fork response has no valid owner / name (%s)", created.repo.full_name);
        return false;
    }
    // Forking is asynchronous: GitHub answers 202 with the future fork; it can take a while to become reachable.
    const f64 deadline = timer_now() + (timeout_ms ? timeout_ms : 120000) / 1000.0;
    for (;;) {
        u32 status = 0;
        if (get_repo(host, created.repo.owner, created.repo.name, cancel, out, &status, err)) return true;
        if (status != 404) return false;
        if (timer_now() > deadline) {
            err_set(err, "the fork %s did not appear within %u s", created.repo.full_name, (timeout_ms ? timeout_ms : 120000) / 1000);
            return false;
        }
        if (!nap(1000, cancel)) {
            err_set(err, "cancelled");
            return false;
        }
    }
}
