#include "test.h"
#include "gh/auth.h"
#include "gh/gh.h"
#include "git/remote.h"
#include <stdio.h>
#include <string.h>

static u32 slen(const char* s) { return (u32)strlen(s); }

static const GhAccount* find_account(const GhAuthStatus* s, const char* host, const char* login) {
    for (u32 i = 0; i < s->accounts.count; ++i)
        if (!strcmp(gh_auth_str(s, s->accounts.data[i].host), host) && !strcmp(gh_auth_str(s, s->accounts.data[i].login), login))
            return &s->accounts.data[i];
    return nullptr;
}

static const char k_auth_json[] =
    R"({"hosts":{"github.com":[)"
    R"({"state":"success","active":true,"host":"github.com","login":"alice","tokenSource":"keyring","scopes":"gist, read:org, repo","gitProtocol":"https"},)"
    R"({"state":"success","active":false,"host":"github.com","login":"alice-work","tokenSource":"keyring","scopes":"repo","gitProtocol":"https"}],)"
    R"("ghe.example.com":[{"state":"error","error":"HTTP 401: Bad credentials","active":true,"host":"ghe.example.com","login":"bob","tokenSource":"keyring","gitProtocol":"ssh"}],)"
    R"("slow.example.com":[{"state":"timeout","active":true,"host":"slow.example.com","login":"carol","tokenSource":"GH_ENTERPRISE_TOKEN"}]}})";

TEST(test_gh_auth_json, "gh auth status json parse") {
    GhAuthStatus s = {};
    Err err;
    CHECK(gh_auth_parse_json(k_auth_json, slen(k_auth_json), &s, &err));
    CHECK(s.accounts.count == 4);
    const GhAccount* a = find_account(&s, "github.com", "alice");
    CHECK(a && a->active && a->state == GH_AUTH_OK && !strcmp(gh_auth_str(&s, a->scopes), "gist, read:org, repo") &&
          !strcmp(gh_auth_str(&s, a->token_source), "keyring") && !strcmp(gh_auth_str(&s, a->git_protocol), "https"));
    const GhAccount* w = find_account(&s, "github.com", "alice-work");
    CHECK(w && !w->active && w->state == GH_AUTH_OK);
    const GhAccount* b = find_account(&s, "ghe.example.com", "bob");
    CHECK(b && b->state == GH_AUTH_ERROR && !strcmp(gh_auth_str(&s, b->error), "HTTP 401: Bad credentials"));
    const GhAccount* c = find_account(&s, "slow.example.com", "carol");
    CHECK(c && c->state == GH_AUTH_TIMEOUT && c->scopes == 0);

    CHECK(gh_auth_active(&s, nullptr) == a);
    CHECK(gh_auth_active(&s, "GitHub.com") == a);
    CHECK(gh_auth_active(&s, "ghe.example.com") == nullptr);       // broken account
    CHECK(gh_auth_knows_host(&s, "ghe.example.com") && !gh_auth_knows_host(&s, "other.example"));
    char host[256];
    CHECK(gh_auth_is_gh_url(&s, "git@github.com:o/r.git", host, sizeof(host)) && !strcmp(host, "github.com"));
    CHECK(gh_auth_is_gh_url(&s, "https://ghe.example.com/o/r", host, sizeof(host)));
    CHECK(!gh_auth_is_gh_url(&s, "https://gitlab.com/o/r", host, sizeof(host)) && !strcmp(host, "gitlab.com"));
    CHECK(gh_auth_is_gh_url(nullptr, "https://github.com/o/r", nullptr, 0));
    CHECK(!gh_auth_is_gh_url(&s, "not a url", host, sizeof(host)) && host[0] == 0);
    gh_auth_free(&s);
}

TEST(test_gh_auth_json_edge, "gh auth status json edge cases") {
    GhAuthStatus s = {};
    Err err;
    const char* empty = R"({"hosts":{}})";
    CHECK(gh_auth_parse_json(empty, slen(empty), &s, &err) && s.accounts.count == 0);
    CHECK(gh_auth_active(&s, nullptr) == nullptr);
    gh_auth_free(&s);

    // Wrong types everywhere: non-array host entries skipped, non-object accounts skipped, odd fields degrade.
    const char* odd = R"({"hosts":{"github.com":{"x":1},"h2":[1,"x",{"login":5,"active":"yes","state":null,"scopes":[1]}]},"extra":true})";
    CHECK(gh_auth_parse_json(odd, slen(odd), &s, &err));
    CHECK(s.accounts.count == 1);
    if (s.accounts.count == 1) {
        const GhAccount* a = &s.accounts.data[0];
        CHECK(!strcmp(gh_auth_str(&s, a->host), "h2") && !strcmp(gh_auth_str(&s, a->login), "5"));
        CHECK(!a->active && a->state == GH_AUTH_ERROR && a->scopes == 0);
    }
    gh_auth_free(&s);

    const char* bad[] = { R"({"hosts":[]})", R"({"nohosts":{}})", "not json", "", R"({"hosts":{"github.com":[{"login":"x"})" };
    for (const char* b : bad) {
        CHECKF(!gh_auth_parse_json(b, slen(b), &s, &err), "accepted: %s", b);
        CHECK(err.msg[0] != 0);
        gh_auth_free(&s);
    }
}

static const char k_auth_text_new[] =
    "github.com\n"
    "  \xE2\x9C\x93 Logged in to github.com account alice (keyring)\n"
    "  - Active account: true\n"
    "  - Git operations protocol: https\n"
    "  - Token: gho_************************************\n"
    "  - Token scopes: 'gist', 'read:org', 'repo', 'workflow'\n"
    "\n"
    "  \xE2\x9C\x93 Logged in to github.com account alice-work (keyring)\n"
    "  - Active account: false\n"
    "  - Git operations protocol: https\n"
    "  - Token: gho_************************************\n"
    "  - Token scopes: 'repo'\n"
    "\n"
    "ghe.example.com\n"
    "  X Failed to log in to ghe.example.com account bob (keyring)\n"
    "  - Active account: true\n"
    "  - The token in keyring is invalid.\n"
    "  - To re-authenticate, run: gh auth login -h ghe.example.com\n"
    "  - To forget about this account, run: gh auth logout -h ghe.example.com -u bob\n";

static const char k_auth_text_old[] =
    "github.com\r\n"
    "  \xE2\x9C\x93 Logged in to github.com as monalisa (oauth_token)\r\n"
    "  \xE2\x9C\x93 Git operations for github.com configured to use ssh protocol.\r\n"
    "  \xE2\x9C\x93 Token: *******************\r\n"
    "  \xE2\x9C\x93 Token scopes: gist, read:org, repo, workflow\r\n";

TEST(test_gh_auth_text, "gh auth status text parse") {
    GhAuthStatus s = {};
    Err err;
    CHECK(gh_auth_parse_text(k_auth_text_new, slen(k_auth_text_new), &s, &err));
    CHECK(s.accounts.count == 3);
    const GhAccount* a = find_account(&s, "github.com", "alice");
    CHECK(a && a->active && a->state == GH_AUTH_OK && !strcmp(gh_auth_str(&s, a->token_source), "keyring") &&
          !strcmp(gh_auth_str(&s, a->scopes), "gist, read:org, repo, workflow") &&
          !strcmp(gh_auth_str(&s, a->git_protocol), "https"));
    const GhAccount* w = find_account(&s, "github.com", "alice-work");
    CHECK(w && !w->active && !strcmp(gh_auth_str(&s, w->scopes), "repo"));
    const GhAccount* b = find_account(&s, "ghe.example.com", "bob");
    CHECK(b && b->active && b->state == GH_AUTH_ERROR &&
          !strcmp(gh_auth_str(&s, b->error), "The token in keyring is invalid."));
    CHECK(gh_auth_active(&s, "github.com") == a && !gh_auth_active(&s, "ghe.example.com"));
    // Tokens (even masked) are never kept.
    bool has_token = false;
    for (u32 i = 0; i + 4 <= s.text.count; ++i)
        if (!memcmp(s.text.data + i, "gho_", 4) || !memcmp(s.text.data + i, "****", 4)) has_token = true;
    CHECK(!has_token);
    gh_auth_free(&s);

    CHECK(gh_auth_parse_text(k_auth_text_old, slen(k_auth_text_old), &s, &err));
    CHECK(s.accounts.count == 1);
    const GhAccount* m = find_account(&s, "github.com", "monalisa");
    CHECK(m && m->active && m->state == GH_AUTH_OK && !strcmp(gh_auth_str(&s, m->token_source), "oauth_token") &&
          !strcmp(gh_auth_str(&s, m->git_protocol), "ssh") &&
          !strcmp(gh_auth_str(&s, m->scopes), "gist, read:org, repo, workflow"));
    gh_auth_free(&s);

    const char* none = "You are not logged into any GitHub hosts. To log in, run: gh auth login\n";
    CHECK(gh_auth_parse_text(none, slen(none), &s, &err) && s.accounts.count == 0);
    gh_auth_free(&s);
    const char* junk = "\x01\x02 garbage\n   indented without host\n";
    CHECK(gh_auth_parse_text(junk, slen(junk), &s, &err) && s.accounts.count == 0);
    gh_auth_free(&s);
    CHECK(gh_auth_parse_text("", 0, &s, &err) && s.accounts.count == 0);
    gh_auth_free(&s);
}

TEST(test_gh_auth_for_url, "gh auth credential override per url") {
    GhAuthStatus s = {};
    Err err;
    CHECK(gh_auth_parse_json(k_auth_json, slen(k_auth_json), &s, &err));
    char host[256], helper[1200];
    if (!g_gh.ok) gh_env_init(nullptr);
    if (g_gh.ok) {
        CHECK(gh_auth_for_url(&s, "https://github.com/o/r.git", host, sizeof(host), helper, sizeof(helper)));
        CHECKF(!strcmp(host, "github.com") && strstr(helper, "auth git-credential") && helper[0] == '!', "%s %s", host, helper);
        CHECK(gh_auth_for_url(&s, "https://user@GitHub.com:443/o/r", host, sizeof(host), helper, sizeof(helper)));
    } else {
        printf("  (gh not installed: credential helper part skipped)\n");
    }
    const char* no[] = {
        "git@github.com:o/r.git",               // ssh: user's keys
        "ssh://git@github.com/o/r",
        "http://github.com/o/r",                // helper is keyed on https
        "https://github.com:8443/o/r",
        "https://ghe.example.com/o/r",          // account in error state
        "https://gitlab.com/o/r",
        "C:/local/repo",
    };
    for (const char* url : no) {
        CHECKF(!gh_auth_for_url(&s, url, host, sizeof(host), helper, sizeof(helper)), "override for %s", url);
        CHECK(host[0] == 0 && helper[0] == 0);
    }
    CHECK(!gh_auth_for_url(&s, "https://github.com/o/r", host, 4, helper, sizeof(helper)));   // host doesn't fit
    // The GitRemoteAuth form (GitNetOpts.auth).
    GhCredBuf buf;
    GitRemoteAuth auth = { "stale", "stale" };
    CHECK(!gh_auth_for_url(&s, "git@github.com:o/r.git", &buf, &auth) && !auth.cred_host && !auth.cred_helper);
    if (g_gh.ok) {
        CHECK(gh_auth_for_url(&s, "https://github.com/o/r.git", &buf, &auth));
        CHECK(auth.cred_host == buf.host && auth.cred_helper == buf.helper && !strcmp(auth.cred_host, "github.com") &&
              strstr(auth.cred_helper, "auth git-credential"));
    }
    gh_auth_free(&s);
}
