#include "gh/checks.h"
#include "core/json.h"
#include "gh/gh.h"
#include "gh/remote_url.h"
#include <stdio.h>
#include <string.h>

void gh_checks_free(GhChecks* c) {
    vec_free(&c->checks);
    vec_free(&c->text);
    *c = {};
}

const char* gh_outcome_name(u8 o) {
    switch (o) {
        case GH_OUT_PENDING: return "pending";
        case GH_OUT_SUCCESS: return "success";
        case GH_OUT_FAILURE: return "failure";
        case GH_OUT_NEUTRAL: return "neutral";
        default: return "none";
    }
}

static const char* field(const JsonDoc* d, u32 obj, const char* key) { return json_str(d, json_get(d, obj, key)); }

namespace {
struct GhNameCode {
    const char* name;
    u8 code;
};
}  // namespace

static const GhNameCode k_status[] = {
    { "queued", GH_CS_QUEUED }, { "in_progress", GH_CS_IN_PROGRESS }, { "completed", GH_CS_COMPLETED },
    { "pending", GH_CS_PENDING }, { "waiting", GH_CS_PENDING },       { "requested", GH_CS_PENDING },
};

static const GhNameCode k_conclusion[] = {
    { "success", GH_CC_SUCCESS },     { "failure", GH_CC_FAILURE },     { "neutral", GH_CC_NEUTRAL },
    { "cancelled", GH_CC_CANCELLED }, { "skipped", GH_CC_SKIPPED },     { "timed_out", GH_CC_TIMED_OUT },
    { "action_required", GH_CC_ACTION_REQUIRED }, { "stale", GH_CC_STALE }, { "startup_failure", GH_CC_STARTUP_FAILURE },
    { "error", GH_CC_ERROR },
};

static u8 lookup(const GhNameCode* t, u32 n, const char* s, u8 missing, u8 other) {
    if (!s[0]) return missing;
    for (u32 i = 0; i < n; ++i)
        if (!strcmp(t[i].name, s)) return t[i].code;
    return other;
}

static u8 conclusion_outcome(u8 c) {
    switch (c) {
        case GH_CC_SUCCESS: return GH_OUT_SUCCESS;
        case GH_CC_FAILURE: case GH_CC_CANCELLED: case GH_CC_TIMED_OUT: case GH_CC_ACTION_REQUIRED:
        case GH_CC_STARTUP_FAILURE: case GH_CC_ERROR: return GH_OUT_FAILURE;
        default: return GH_OUT_NEUTRAL;     // neutral, skipped, stale, unknown
    }
}

bool gh_checks_parse_runs(const char* json, u32 len, GhChecks* out, Err* err) {
    gh_text_add(&out->text, nullptr);
    u32 pos = 0, s, e;
    JsonDoc d = {};
    bool ok = true;
    while (gh_json_next_value(json, len, &pos, &s, &e)) {
        if (!json_parse(&d, json + s, e - s)) {
            err_set(err, "could not parse the check runs: %s", d.err);
            ok = false;
            break;
        }
        const u32 runs = json_get(&d, 0, "check_runs");
        if (json_kind(&d, runs) != JSON_ARRAY) {
            if (json_kind(&d, 0) == JSON_OBJECT && json_get(&d, 0, "total_count") != JSON_NONE) continue;
            const char* msg = field(&d, 0, "message");
            err_set(err, "unexpected check runs response%s%s", msg[0] ? ": " : "", msg);
            ok = false;
            break;
        }
        for (u32 o = d.nodes.data[runs].first; o != JSON_NONE; o = d.nodes.data[o].next) {
            if (json_kind(&d, o) != JSON_OBJECT) continue;
            GhCheck c = {};
            c.source = GH_CHECK_RUN;
            c.name = gh_text_add(&out->text, field(&d, o, "name"));
            const u32 app = json_get(&d, o, "app");
            const char* app_name = field(&d, app, "name");
            c.app = gh_text_add(&out->text, app_name[0] ? app_name : field(&d, app, "slug"));
            c.description = gh_text_add(&out->text, field(&d, json_get(&d, o, "output"), "title"));
            const char* url = field(&d, o, "details_url");
            c.url = gh_text_add(&out->text, url[0] ? url : field(&d, o, "html_url"));
            c.started_at = gh_text_add(&out->text, field(&d, o, "started_at"));
            c.completed_at = gh_text_add(&out->text, field(&d, o, "completed_at"));
            c.status = lookup(k_status, ARRAY_COUNT(k_status), field(&d, o, "status"), GH_CS_OTHER, GH_CS_OTHER);
            c.conclusion = lookup(k_conclusion, ARRAY_COUNT(k_conclusion), field(&d, o, "conclusion"), GH_CC_NONE, GH_CC_OTHER);
            c.outcome = c.status == GH_CS_COMPLETED ? conclusion_outcome(c.conclusion) : GH_OUT_PENDING;
            vec_push(&out->checks, c);
        }
    }
    json_free(&d);
    return ok;
}

bool gh_checks_parse_status(const char* json, u32 len, GhChecks* out, Err* err) {
    gh_text_add(&out->text, nullptr);
    JsonDoc d = {};
    if (!json_parse(&d, json, len) || json_kind(&d, 0) != JSON_OBJECT) {
        err_set(err, "could not parse the commit status: %s", d.err[0] ? d.err : "not an object");
        json_free(&d);
        return false;
    }
    // No statuses at all still reports "state": "pending": only the entries count.
    const u32 list = json_get(&d, 0, "statuses");
    if (json_kind(&d, list) == JSON_ARRAY) {
        for (u32 o = d.nodes.data[list].first; o != JSON_NONE; o = d.nodes.data[o].next) {
            if (json_kind(&d, o) != JSON_OBJECT) continue;
            GhCheck c = {};
            c.source = GH_CHECK_STATUS;
            c.name = gh_text_add(&out->text, field(&d, o, "context"));
            c.app = gh_text_add(&out->text, field(&d, json_get(&d, o, "creator"), "login"));
            c.description = gh_text_add(&out->text, field(&d, o, "description"));
            c.url = gh_text_add(&out->text, field(&d, o, "target_url"));
            c.started_at = gh_text_add(&out->text, field(&d, o, "created_at"));
            c.completed_at = gh_text_add(&out->text, field(&d, o, "updated_at"));
            const char* state = field(&d, o, "state");
            if (!strcmp(state, "pending")) {
                c.status = GH_CS_PENDING;
                c.outcome = GH_OUT_PENDING;
            } else {
                c.conclusion = lookup(k_conclusion, ARRAY_COUNT(k_conclusion), state, GH_CC_NONE, GH_CC_OTHER);
                c.status = c.conclusion == GH_CC_NONE || c.conclusion == GH_CC_OTHER ? GH_CS_OTHER : GH_CS_COMPLETED;
                c.outcome = conclusion_outcome(c.conclusion);
            }
            vec_push(&out->checks, c);
        }
    }
    json_free(&d);
    return true;
}

static u32 outcome_rank(u8 o) {
    switch (o) {
        case GH_OUT_FAILURE: return 0;
        case GH_OUT_PENDING: return 1;
        case GH_OUT_SUCCESS: return 2;
        default: return 3;
    }
}

static bool check_less(const GhChecks* cs, const GhCheck& a, const GhCheck& b) {
    const u32 ra = outcome_rank(a.outcome), rb = outcome_rank(b.outcome);
    if (ra != rb) return ra < rb;
    return _stricmp(gh_checks_str(cs, a.name), gh_checks_str(cs, b.name)) < 0;
}

void gh_checks_finish(GhChecks* out) {
    GhCheck* c = out->checks.data;
    const u32 n = out->checks.count;
    for (u32 i = 1; i < n; ++i) {       // insertion sort: stable, a few hundred entries at most
        const GhCheck x = c[i];
        u32 j = i;
        while (j && check_less(out, x, c[j - 1])) {
            c[j] = c[j - 1];
            --j;
        }
        c[j] = x;
    }
    out->n_pending = out->n_success = out->n_failure = out->n_neutral = 0;
    for (u32 i = 0; i < n; ++i) {
        switch (c[i].outcome) {
            case GH_OUT_PENDING: ++out->n_pending; break;
            case GH_OUT_SUCCESS: ++out->n_success; break;
            case GH_OUT_FAILURE: ++out->n_failure; break;
            default: ++out->n_neutral; break;
        }
    }
    out->aggregate = !n ? GH_OUT_NONE
                     : out->n_failure ? GH_OUT_FAILURE
                     : out->n_pending ? GH_OUT_PENDING
                     : out->n_success ? GH_OUT_SUCCESS
                                      : GH_OUT_NEUTRAL;
}

static bool valid_sha(const char* s) {
    u32 n = 0;
    for (; s && s[n]; ++n) {
        const char c = s[n];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) || n >= 64) return false;
    }
    return n >= 4;
}

// One GET; false = error (err set). *none = 404 / 422 (unknown commit: no checks).
static bool fetch(const char* host, const char* path, bool paginate, std::atomic<bool>* cancel, ProcResult* r,
                  bool* none, Err* err) {
    GhApiCall c = {};
    c.host = host;
    c.path = path;
    c.paginate = paginate;
    c.cancel = cancel;
    u32 status = 0;
    *none = false;
    if (gh_api(&c, r, &status)) return true;
    if (status == 404 || status == 422) {
        *none = true;
        return true;
    }
    gh_err(err, r);
    return false;
}

bool gh_checks_get(const char* host, const char* owner, const char* name, const char* sha, std::atomic<bool>* cancel,
                   GhChecks* out, Err* err) {
    *out = {};
    if (host && host[0] && !gh_valid_host(host)) {
        err_set(err, "invalid host name: %s", host);
        return false;
    }
    if (!gh_valid_owner(owner) || !gh_valid_name(name) || !valid_sha(sha)) {
        err_set(err, "invalid repository or commit: %s/%s %s", owner ? owner : "", name ? name : "", sha ? sha : "");
        return false;
    }
    char path[400];
    snprintf(path, sizeof(path), "repos/%s/%s/commits/%s/check-runs?per_page=100", owner, name, sha);
    ProcResult r;
    bool none = false;
    bool ok = fetch(host, path, true, cancel, &r, &none, err);
    if (ok && !none) ok = gh_checks_parse_runs(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    if (ok) {
        snprintf(path, sizeof(path), "repos/%s/%s/commits/%s/status", owner, name, sha);
        ok = fetch(host, path, false, cancel, &r, &none, err);
        if (ok && !none) ok = gh_checks_parse_status(r.out.data, r.out.count, out, err);
        proc_result_free(&r);
    }
    if (!ok) {
        gh_checks_free(out);
        return false;
    }
    gh_checks_finish(out);
    return true;
}
