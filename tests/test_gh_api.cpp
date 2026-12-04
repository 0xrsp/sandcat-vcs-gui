#include "test.h"
#include "core/json.h"
#include "gh/gh.h"
#include "gh/pulls.h"
#include "gh/repos.h"
#include "gh/user.h"
#include <string.h>

static u32 slen(const char* s) { return (u32)strlen(s); }

// ---- shared helpers ----

TEST(test_gh_json_values, "gh paginate value splitter") {
    struct Case {
        const char* text;
        u32 count;
    };
    const Case cases[] = {
        { "", 0 },
        { "  \n ", 0 },
        { "[]", 1 },
        { "[1][2]", 2 },
        { "[1]\n[2]\r\n[3]", 3 },
        { R"({"a":"]}"}{"b":"\"}{"})", 2 },
        { R"([{"x":[1,{"y":"[["}]}][])", 2 },
        { "[1, 2", 1 },             // unterminated: one value to the end
        { "\"str\\\"\" 12 true", 3 },
        { "]]]]", 1 },              // garbage still advances
        { "\"unterminated\\", 1 },
    };
    for (const Case& c : cases) {
        u32 pos = 0, s = 0, e = 0, n = 0;
        const u32 len = slen(c.text);
        while (gh_json_next_value(c.text, len, &pos, &s, &e) && n < 100) {
            CHECK(s < e && e <= len);
            ++n;
        }
        CHECKF(n == c.count, "'%s': %u values, want %u", c.text, n, c.count);
        CHECK(pos == len);
    }
    // Values come back exactly.
    const char* t = R"([1] {"a":2})";
    u32 pos = 0, s, e;
    CHECK(gh_json_next_value(t, slen(t), &pos, &s, &e) && e - s == 3 && !memcmp(t + s, "[1]", 3));
    CHECK(gh_json_next_value(t, slen(t), &pos, &s, &e) && e - s == 7 && !memcmp(t + s, R"({"a":2})", 7));
}

TEST(test_gh_helpers, "gh http status, text table, copy, time") {
    ProcResult r = {};
    const char* msg = "gh: Not Found (HTTP 404)\n";
    buf_append(&r.err, msg, slen(msg));
    CHECK(gh_http_status(&r) == 404);
    r.err.count = 0;
    const char* two = "first (HTTP 500)\ngh: No commit found for SHA: x (HTTP 422)\n";
    buf_append(&r.err, two, slen(two));
    CHECK(gh_http_status(&r) == 422);
    r.err.count = 0;
    const char* odd = "(HTTP 4x) (HTTP 1234) (HTTP ";
    buf_append(&r.err, odd, slen(odd));
    CHECK(gh_http_status(&r) == 0);
    proc_result_free(&r);
    ProcResult none = {};
    CHECK(gh_http_status(&none) == 0);

    Vec<char> text = {};
    CHECK(gh_text_add(&text, nullptr) == 0 && text.count == 1);
    const u32 a = gh_text_add(&text, "abc");
    const u32 b = gh_text_add(&text, "");
    const u32 c = gh_text_add(&text, "x");
    CHECK(a == 1 && b == 0 && c == 5 && !strcmp(text.data + a, "abc") && !strcmp(text.data + c, "x") && text.data[0] == 0);
    vec_free(&text);

    char small[3];
    gh_copy(small, sizeof(small), "a\xC3\xA9");     // "aé" doesn't fit in 2 bytes + NUL: cut before the é
    CHECK(!strcmp(small, "a"));
    gh_copy(small, sizeof(small), nullptr);
    CHECK(small[0] == 0);
    char big[8];
    gh_copy(big, sizeof(big), "\xC3\xA9\xC3\xA9");
    CHECK(!strcmp(big, "\xC3\xA9\xC3\xA9"));

    CHECK(gh_parse_time("2026-01-01T00:00:00Z") == 1767225600);
    CHECK(gh_parse_time("2026-01-01T02:00:00+02:00") == 1767225600);
    CHECK(gh_parse_time("2025-12-31T19:00:00.123-05:00") == 1767225600);
    CHECK(gh_parse_time("2024-02-29T12:00:00Z") == 1709208000);
    CHECK(gh_parse_time("2026-13-01T00:00:00Z") == 0);
    CHECK(gh_parse_time("2026-01-01") == 0);
    CHECK(gh_parse_time("2026-01-01T00:00:00junk") == 0);
    CHECK(gh_parse_time("") == 0 && gh_parse_time(nullptr) == 0);
}

// ---- user ----

TEST(test_gh_user_parse, "gh user parse") {
    const char* full = R"({"login":"octocat","id":583231,"node_id":"MDQ6VXNlcjU4MzIzMQ==","name":"The Octocat",)"
                       R"("email":null,"html_url":"https://github.com/octocat","site_admin":false,"plan":{"name":"pro"}})";
    GhUser u;
    Err err;
    CHECK(gh_user_parse(full, slen(full), &u, &err));
    CHECK(u.id == 583231 && !strcmp(u.login, "octocat") && !strcmp(u.name, "The Octocat") && u.email[0] == 0 &&
          !strcmp(u.html_url, "https://github.com/octocat"));
    char mail[256];
    CHECK(gh_user_noreply_email(&u, nullptr, mail, sizeof(mail)) && !strcmp(mail, "583231+octocat@users.noreply.github.com"));
    CHECK(gh_user_noreply_email(&u, "ghe.example.com", mail, sizeof(mail)) &&
          !strcmp(mail, "583231+octocat@users.noreply.ghe.example.com"));
    CHECK(!gh_user_noreply_email(&u, nullptr, mail, 10) && mail[0] == 0);

    const char* odd = R"({"login":"x","id":"12","name":7,"email":"x@example.com","html_url":null})";
    CHECK(gh_user_parse(odd, slen(odd), &u, &err));
    CHECK(u.id == 12 && !strcmp(u.name, "7") && !strcmp(u.email, "x@example.com") && u.html_url[0] == 0);

    const char* neg = R"({"login":"x","id":-5})";
    CHECK(gh_user_parse(neg, slen(neg), &u, &err) && u.id == 0);
    CHECK(!gh_user_noreply_email(&u, nullptr, mail, sizeof(mail)));

    const char* bad[] = { R"({"id":1})", R"({"login":null})", "[]", "{", "", R"({"login":{"a":1}})" };
    for (const char* b : bad) CHECKF(!gh_user_parse(b, slen(b), &u, &err) && err.msg[0], "accepted: %s", b);
}

// ---- repositories ----

static const char k_repo_a[] =
    R"({"id":1,"name":"alpha","full_name":"me/alpha","private":true,"owner":{"login":"me","id":9},)"
    R"("description":"café \"quoted\"","fork":false,"archived":false,"clone_url":"https://github.com/me/alpha.git",)"
    R"("ssh_url":"git@github.com:me/alpha.git","html_url":"https://github.com/me/alpha","default_branch":"main",)"
    R"("pushed_at":"2026-01-01T00:00:00Z"})";
static const char k_repo_b[] =
    R"({"name":"beta","full_name":"org/beta","private":"yes","owner":null,"description":null,"fork":true,)"
    R"("archived":true,"clone_url":null,"pushed_at":null,"default_branch":5})";

TEST(test_gh_repos_parse, "gh repos list parse") {
    Vec<char> json = {};
    buf_printf(&json, "[%s,%s,42,\"str\",{\"id\":3}]", k_repo_a, k_repo_b);
    GhRepoList l = {};
    Err err;
    CHECK(gh_repos_parse(json.data, json.count, &l, &err));
    CHECK(l.repos.count == 2);      // 42, "str" and the nameless object are skipped
    if (l.repos.count == 2) {
        const GhRepo* a = &l.repos.data[0];
        CHECK(!strcmp(gh_repo_str(&l, a->full_name), "me/alpha") && !strcmp(gh_repo_str(&l, a->owner), "me") &&
              !strcmp(gh_repo_str(&l, a->name), "alpha") && a->is_private && !a->fork && !a->archived);
        CHECK(!strcmp(gh_repo_str(&l, a->description), "caf\xC3\xA9 \"quoted\""));
        CHECK(!strcmp(gh_repo_str(&l, a->clone_url), "https://github.com/me/alpha.git") &&
              !strcmp(gh_repo_str(&l, a->ssh_url), "git@github.com:me/alpha.git") &&
              !strcmp(gh_repo_str(&l, a->html_url), "https://github.com/me/alpha") &&
              !strcmp(gh_repo_str(&l, a->default_branch), "main") && a->pushed_unix == 1767225600);
        const GhRepo* b = &l.repos.data[1];
        CHECK(!strcmp(gh_repo_str(&l, b->full_name), "org/beta") && b->owner == 0 && b->description == 0 &&
              !b->is_private && b->fork && b->archived && b->clone_url == 0 && b->pushed_unix == 0 &&
              !strcmp(gh_repo_str(&l, b->default_branch), "5"));
    }
    gh_repo_list_free(&l);

    // --paginate pages back to back (older gh), empty pages, whitespace between, --slurp's array of arrays.
    json.count = 0;
    buf_printf(&json, "[%s][]\n[%s]", k_repo_a, k_repo_b);
    CHECK(gh_repos_parse(json.data, json.count, &l, &err) && l.repos.count == 2);
    gh_repo_list_free(&l);
    json.count = 0;
    buf_printf(&json, "[[%s],[%s,%s]]", k_repo_a, k_repo_b, k_repo_a);
    CHECK(gh_repos_parse(json.data, json.count, &l, &err) && l.repos.count == 3);
    gh_repo_list_free(&l);
    CHECK(gh_repos_parse("[]", 2, &l, &err) && l.repos.count == 0);
    gh_repo_list_free(&l);
    CHECK(gh_repos_parse("", 0, &l, &err) && l.repos.count == 0);
    gh_repo_list_free(&l);

    const char* errbody = R"({"message":"Bad credentials","documentation_url":"https://docs.github.com/rest"})";
    CHECK(!gh_repos_parse(errbody, slen(errbody), &l, &err) && strstr(err.msg, "Bad credentials"));
    gh_repo_list_free(&l);
    json.count = 0;
    buf_printf(&json, "[%s][{\"name\":", k_repo_a);
    CHECK(!gh_repos_parse(json.data, json.count, &l, &err) && err.msg[0]);
    gh_repo_list_free(&l);
    vec_free(&json);
}

TEST(test_gh_repo_info_parse, "gh repo info parse") {
    const char* fork = R"({"name":"cli","full_name":"me/cli","owner":{"login":"me"},"fork":true,"private":false,)"
                       R"("visibility":"public","archived":false,"default_branch":"trunk","html_url":"https://github.com/me/cli",)"
                       R"("clone_url":"https://github.com/me/cli.git","ssh_url":"git@github.com:me/cli.git",)"
                       R"("permissions":{"admin":true,"maintain":true,"push":true,"triage":true,"pull":true},)"
                       R"("parent":{"name":"cli","full_name":"cli/cli","owner":{"login":"cli"},"default_branch":"trunk",)"
                       R"("clone_url":"https://github.com/cli/cli.git","html_url":"https://github.com/cli/cli"},)"
                       R"("source":{"full_name":"cli/cli"}})";
    GhRepoInfo i;
    Err err;
    CHECK(gh_repo_info_parse(fork, slen(fork), &i, &err));
    CHECK(!strcmp(i.repo.full_name, "me/cli") && !strcmp(i.repo.owner, "me") && !strcmp(i.repo.default_branch, "trunk"));
    CHECK(i.fork && !i.is_private && !strcmp(i.visibility, "public") && i.perm_admin && i.perm_push && i.perm_pull);
    CHECK(i.has_parent && !strcmp(i.parent.full_name, "cli/cli") && !strcmp(i.parent.owner, "cli") &&
          !strcmp(i.parent.clone_url, "https://github.com/cli/cli.git") && !strcmp(i.parent.default_branch, "trunk") &&
          i.parent.ssh_url[0] == 0);

    const char* plain = R"({"name":"r","full_name":"o/r","private":true,"parent":null,"permissions":"x","description":null})";
    CHECK(gh_repo_info_parse(plain, slen(plain), &i, &err));
    CHECK(!i.has_parent && !i.fork && i.is_private && !strcmp(i.visibility, "private") && !i.perm_pull &&
          i.description[0] == 0 && i.repo.owner[0] == 0);
    const char* novis = R"({"name":"r"})";
    CHECK(gh_repo_info_parse(novis, slen(novis), &i, &err) && i.visibility[0] == 0);

    // A long multi-byte description is cut at a character boundary.
    Vec<char> json = {};
    buf_printf(&json, "{\"name\":\"r\",\"description\":\"");
    for (u32 k = 0; k < 600; ++k) buf_append(&json, "\xC3\xA9", 2);
    buf_printf(&json, "\"}");
    CHECK(gh_repo_info_parse(json.data, json.count, &i, &err));
    const u32 dlen = slen(i.description);
    CHECK(dlen > 500 && dlen < sizeof(i.description) && dlen % 2 == 0);
    vec_free(&json);

    const char* bad[] = { "[]", R"({"id":1})", "{\"name\":", "" };
    for (const char* b : bad) CHECKF(!gh_repo_info_parse(b, slen(b), &i, &err) && err.msg[0], "accepted: %s", b);
}

TEST(test_gh_orgs_parse, "gh orgs parse") {
    const char* json = R"([{"login":"acme","id":1},{"login":null},{"x":1},7][{"login":"zeta"}])";
    GhOrgList l = {};
    Err err;
    CHECK(gh_orgs_parse(json, slen(json), &l, &err));
    CHECK(l.logins.count == 2 && !strcmp(gh_org_str(&l, l.logins.data[0]), "acme") &&
          !strcmp(gh_org_str(&l, l.logins.data[1]), "zeta"));
    gh_org_list_free(&l);
    CHECK(gh_orgs_parse("[]", 2, &l, &err) && l.logins.count == 0);
    gh_org_list_free(&l);
    CHECK(!gh_orgs_parse("{\"message\":\"x\"}", 15, &l, &err));
    gh_org_list_free(&l);
}

TEST(test_gh_repo_create_body, "gh repo create request body") {
    Vec<char> body = {};
    gh_repo_create_body("my-repo", "Says \"hi\"\n", true, &body);
    JsonDoc d = {};
    CHECK(json_parse(&d, body.data, body.count));
    CHECK(!strcmp(json_str(&d, json_get(&d, 0, "name")), "my-repo"));
    CHECK(!strcmp(json_str(&d, json_get(&d, 0, "description")), "Says \"hi\"\n"));
    bool v = false;
    CHECK(json_bool(&d, json_get(&d, 0, "private"), &v) && v);
    CHECK(json_bool(&d, json_get(&d, 0, "auto_init"), &v) && !v);
    json_free(&d);
    body.count = 0;
    gh_repo_create_body("x", nullptr, false, &body);
    CHECK(json_parse(&d, body.data, body.count) && json_get(&d, 0, "description") == JSON_NONE);
    CHECK(json_bool(&d, json_get(&d, 0, "private"), &v) && !v);
    json_free(&d);
    vec_free(&body);
    // Invalid input is refused before any gh call.
    GhRepoInfo i;
    Err err;
    CHECK(!gh_repo_create(nullptr, nullptr, "bad name", nullptr, false, nullptr, &i, &err) && err.msg[0]);
    CHECK(!gh_repo_create(nullptr, "bad/org", "ok", nullptr, false, nullptr, &i, &err));
    CHECK(!gh_repo_fork(nullptr, "o", "..", nullptr, 0, nullptr, &i, &err));
    CHECK(!gh_repo_info("bad host", "o", "r", nullptr, &i, &err));
}

// ---- pull requests ----

TEST(test_gh_pulls_parse, "gh pulls parse") {
    const char* one = R"([{"number":42,"title":"Add x","html_url":"https://github.com/o/r/pull/42","draft":true,"state":"open",)"
                      R"("base":{"ref":"main","user":{"login":"o"}},"head":{"ref":"feat/x","user":{"login":"me"}}},)"
                      R"({"number":41,"title":"older"}])";
    GhPull p;
    Err err;
    CHECK(gh_pulls_parse(one, slen(one), &p, &err));
    CHECK(p.found && p.number == 42 && p.draft && !strcmp(p.title, "Add x") &&
          !strcmp(p.html_url, "https://github.com/o/r/pull/42") && !strcmp(p.base_ref, "main") &&
          !strcmp(p.base_owner, "o") && !strcmp(p.head_ref, "feat/x") && !strcmp(p.head_owner, "me"));
    CHECK(gh_pulls_parse("[]", 2, &p, &err) && !p.found);
    const char* odd = R"([1,{"number":null},{"number":"x"},{"number":7,"draft":"no","base":null,"head":[]}])";
    CHECK(gh_pulls_parse(odd, slen(odd), &p, &err) && p.found && p.number == 7 && !p.draft && p.base_ref[0] == 0);
    const char* bad[] = { R"({"message":"Not Found"})", "[", "" };
    for (const char* b : bad) CHECKF(!gh_pulls_parse(b, slen(b), &p, &err) && !p.found, "accepted: %s", b);
    // Invalid input is refused before any gh call.
    CHECK(!gh_pull_for_branch(nullptr, "o", "r", nullptr, "", nullptr, &p, &err));
    CHECK(!gh_pull_for_branch(nullptr, "o/x", "r", nullptr, "b", nullptr, &p, &err));
    CHECK(!gh_pull_for_branch(nullptr, "o", "r", "{owner}", "b", nullptr, &p, &err));
}
