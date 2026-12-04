#include "test.h"
#include "gh/checks.h"
#include <string.h>

static u32 slen(const char* s) { return (u32)strlen(s); }

// Two --paginate pages back to back (objects are never merged by gh).
static const char k_runs[] =
    R"({"total_count":3,"check_runs":[)"
    R"({"id":1,"name":"build","status":"completed","conclusion":"success","details_url":"https://ci/1","html_url":"https://gh/1",)"
    R"("started_at":"2026-01-01T00:00:00Z","completed_at":"2026-01-01T00:05:00Z","app":{"name":"GitHub Actions","slug":"github-actions"},)"
    R"("output":{"title":"Build ok","summary":null}},)"
    R"({"id":2,"name":"lint","status":"in_progress","conclusion":null,"details_url":null,"html_url":"https://gh/2","app":{"slug":"lint-bot"}}]})"
    "\n"
    R"({"total_count":3,"check_runs":[{"id":3,"name":"test","status":"completed","conclusion":"timed_out","app":null,"output":null}]})";

static const char k_status[] =
    R"({"state":"failure","sha":"abc","total_count":2,"statuses":[)"
    R"({"context":"ci/legacy","state":"error","description":"boom","target_url":"https://ci/x","creator":{"login":"bot"},)"
    R"("created_at":"2026-01-01T00:00:00Z","updated_at":"2026-01-01T00:01:00Z"},)"
    R"({"context":"deploy","state":"pending","target_url":null,"creator":null}]})";

static const GhCheck* by_name(const GhChecks* c, const char* name) {
    for (u32 i = 0; i < c->checks.count; ++i)
        if (!strcmp(gh_checks_str(c, c->checks.data[i].name), name)) return &c->checks.data[i];
    return nullptr;
}

TEST(test_gh_checks_merge, "gh checks runs + statuses merged") {
    GhChecks c = {};
    Err err;
    CHECK(gh_checks_parse_runs(k_runs, slen(k_runs), &c, &err));
    CHECK(gh_checks_parse_status(k_status, slen(k_status), &c, &err));
    gh_checks_finish(&c);
    CHECK(c.checks.count == 5);
    CHECK(c.aggregate == GH_OUT_FAILURE && c.n_failure == 2 && c.n_pending == 2 && c.n_success == 1 && c.n_neutral == 0);
    // Order: failures, pending, success, neutral; by name inside.
    const char* order[] = { "ci/legacy", "test", "deploy", "lint", "build" };
    for (u32 i = 0; i < 5 && i < c.checks.count; ++i)
        CHECKF(!strcmp(gh_checks_str(&c, c.checks.data[i].name), order[i]), "#%u = %s, want %s", i,
               gh_checks_str(&c, c.checks.data[i].name), order[i]);
    const GhCheck* b = by_name(&c, "build");
    CHECK(b && b->source == GH_CHECK_RUN && b->status == GH_CS_COMPLETED && b->conclusion == GH_CC_SUCCESS &&
          b->outcome == GH_OUT_SUCCESS && !strcmp(gh_checks_str(&c, b->app), "GitHub Actions") &&
          !strcmp(gh_checks_str(&c, b->url), "https://ci/1") && !strcmp(gh_checks_str(&c, b->description), "Build ok") &&
          !strcmp(gh_checks_str(&c, b->completed_at), "2026-01-01T00:05:00Z"));
    const GhCheck* l = by_name(&c, "lint");
    CHECK(l && l->status == GH_CS_IN_PROGRESS && l->conclusion == GH_CC_NONE && l->outcome == GH_OUT_PENDING &&
          !strcmp(gh_checks_str(&c, l->app), "lint-bot") && !strcmp(gh_checks_str(&c, l->url), "https://gh/2"));
    const GhCheck* t = by_name(&c, "test");
    CHECK(t && t->conclusion == GH_CC_TIMED_OUT && t->outcome == GH_OUT_FAILURE && t->app == 0 && t->url == 0);
    const GhCheck* s = by_name(&c, "ci/legacy");
    CHECK(s && s->source == GH_CHECK_STATUS && s->conclusion == GH_CC_ERROR && s->outcome == GH_OUT_FAILURE &&
          !strcmp(gh_checks_str(&c, s->app), "bot") && !strcmp(gh_checks_str(&c, s->description), "boom") &&
          !strcmp(gh_checks_str(&c, s->url), "https://ci/x"));
    const GhCheck* d = by_name(&c, "deploy");
    CHECK(d && d->status == GH_CS_PENDING && d->outcome == GH_OUT_PENDING && d->app == 0);
    gh_checks_free(&c);
    CHECK(c.checks.count == 0 && c.text.count == 0);
}

// Aggregate of a list of (status, conclusion) runs.
static u8 aggregate_of(const char* runs_json) {
    GhChecks c = {};
    Err err;
    const bool ok = gh_checks_parse_runs(runs_json, slen(runs_json), &c, &err);
    CHECK(ok);
    gh_checks_finish(&c);
    const u8 a = c.aggregate;
    gh_checks_free(&c);
    return a;
}

TEST(test_gh_checks_aggregate, "gh checks aggregate rules") {
    CHECK(aggregate_of(R"({"check_runs":[]})") == GH_OUT_NONE);
    CHECK(aggregate_of("") == GH_OUT_NONE);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"completed","conclusion":"skipped"},)"
                       R"({"name":"b","status":"completed","conclusion":"neutral"},{"name":"c","status":"completed","conclusion":"stale"}]})") ==
          GH_OUT_NEUTRAL);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"completed","conclusion":"skipped"},)"
                       R"({"name":"b","status":"completed","conclusion":"success"}]})") == GH_OUT_SUCCESS);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"queued"},{"name":"b","status":"completed","conclusion":"success"}]})") ==
          GH_OUT_PENDING);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"queued"},{"name":"b","status":"completed","conclusion":"cancelled"}]})") ==
          GH_OUT_FAILURE);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"completed","conclusion":"action_required"}]})") == GH_OUT_FAILURE);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"waiting"}]})") == GH_OUT_PENDING);
    // Unknown values degrade: an unknown status counts as pending, an unknown conclusion as neutral.
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"brand_new"}]})") == GH_OUT_PENDING);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"completed","conclusion":"brand_new"}]})") == GH_OUT_NEUTRAL);
    CHECK(aggregate_of(R"({"check_runs":[{"name":"a","status":"completed","conclusion":null}]})") == GH_OUT_NEUTRAL);
}

TEST(test_gh_checks_edge, "gh checks odd input") {
    GhChecks c = {};
    Err err;
    // No statuses: "state" is still "pending" - must not count as a pending check.
    const char* empty_status = R"({"state":"pending","statuses":[],"total_count":0})";
    CHECK(gh_checks_parse_status(empty_status, slen(empty_status), &c, &err));
    gh_checks_finish(&c);
    CHECK(c.checks.count == 0 && c.aggregate == GH_OUT_NONE);
    gh_checks_free(&c);

    // Wrong types: check_runs not an array (page skipped), entries not objects (skipped), fields of the wrong type.
    const char* odd = R"({"total_count":0,"check_runs":null}{"check_runs":[1,"x",{"name":5,"status":7,"app":"str","output":[]}]})";
    CHECK(gh_checks_parse_runs(odd, slen(odd), &c, &err));
    gh_checks_finish(&c);
    CHECK(c.checks.count == 1 && !strcmp(gh_checks_str(&c, c.checks.data[0].name), "5") && c.checks.data[0].app == 0 &&
          c.checks.data[0].outcome == GH_OUT_PENDING);
    gh_checks_free(&c);
    const char* odd_status = R"({"statuses":[null,{"state":"weird","context":"c"},{"state":"success"}]})";
    CHECK(gh_checks_parse_status(odd_status, slen(odd_status), &c, &err));
    gh_checks_finish(&c);
    CHECK(c.checks.count == 2 && c.aggregate == GH_OUT_SUCCESS && c.n_neutral == 1);
    gh_checks_free(&c);

    const char* bad_runs[] = { R"({"message":"Resource not accessible by integration"})", R"({"check_runs":[)", "[]" };
    for (const char* b : bad_runs) {
        CHECKF(!gh_checks_parse_runs(b, slen(b), &c, &err) && err.msg[0], "accepted: %s", b);
        gh_checks_free(&c);
    }
    CHECK(!gh_checks_parse_status("[]", 2, &c, &err));
    gh_checks_free(&c);
    CHECK(!gh_checks_parse_status("{", 1, &c, &err));
    gh_checks_free(&c);

    // Arguments are validated before any gh call (they go into an API path).
    const char* bad_sha[] = { "", "abc", "xyz123", "abcd/../x", "{sha}", "0123456789012345678901234567890123456789012345678901234567890123456789" };
    for (const char* s : bad_sha) CHECKF(!gh_checks_get(nullptr, "o", "r", s, nullptr, &c, &err), "accepted sha %s", s);
    CHECK(!gh_checks_get(nullptr, "o/x", "r", "abcdef", nullptr, &c, &err));
    CHECK(!gh_checks_get(nullptr, "o", "r", nullptr, nullptr, &c, &err));
}
