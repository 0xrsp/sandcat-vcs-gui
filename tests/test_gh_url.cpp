#include "test.h"
#include "gh/remote_url.h"
#include <string.h>

TEST(test_gh_url_parse_valid, "gh url parse valid forms") {
    struct Case {
        const char* url;
        const char* host;
        const char* owner;
        const char* name;
        u16 port;
        u8 kind;
    };
    const Case cases[] = {
        { "https://github.com/cli/cli", "github.com", "cli", "cli", 0, GH_URL_HTTPS },
        { "https://github.com/cli/cli.git", "github.com", "cli", "cli", 0, GH_URL_HTTPS },
        { "https://github.com/cli/cli/", "github.com", "cli", "cli", 0, GH_URL_HTTPS },
        { "https://github.com/cli/cli.git/", "github.com", "cli", "cli", 0, GH_URL_HTTPS },
        { "HTTPS://GitHub.COM/Cli/Cli.GIT", "github.com", "Cli", "Cli", 0, GH_URL_HTTPS },
        { "http://github.com/o/r", "github.com", "o", "r", 0, GH_URL_HTTP },
        { "https://user@github.com/o/r.git", "github.com", "o", "r", 0, GH_URL_HTTPS },
        { "https://user:p%40ss@github.com/o/r", "github.com", "o", "r", 0, GH_URL_HTTPS },
        { "https://ghe.example.com:8443/org/repo.git", "ghe.example.com", "org", "repo", 8443, GH_URL_HTTPS },
        { "https://github.com/o/r?tab=readme#top", "github.com", "o", "r", 0, GH_URL_HTTPS },
        { "https://github.com/o-o/r_r-1.x", "github.com", "o-o", "r_r-1.x", 0, GH_URL_HTTPS },
        { "https://github.com/o/my.repo.git", "github.com", "o", "my.repo", 0, GH_URL_HTTPS },
        { "https://octo-org.ghe.com/team/svc", "octo-org.ghe.com", "team", "svc", 0, GH_URL_HTTPS },
        { "git@github.com:o/r.git", "github.com", "o", "r", 0, GH_URL_SCP },
        { "git@github.com:o/r", "github.com", "o", "r", 0, GH_URL_SCP },
        { "git@github.com:o/r.git/", "github.com", "o", "r", 0, GH_URL_SCP },
        { "github.com:o/r", "github.com", "o", "r", 0, GH_URL_SCP },
        { "git@github.com:/o/r.git", "github.com", "o", "r", 0, GH_URL_SCP },
        { "org-123@ghe.corp.example:team/proj.git", "ghe.corp.example", "team", "proj", 0, GH_URL_SCP },
        { "ssh://git@github.com/o/r.git", "github.com", "o", "r", 0, GH_URL_SSH },
        { "ssh://git@github.com:22/o/r", "github.com", "o", "r", 22, GH_URL_SSH },
        { "ssh://git@ssh.github.com:443/o/r.git", "github.com", "o", "r", 0, GH_URL_SSH },
        { "git+ssh://git@github.com/o/r", "github.com", "o", "r", 0, GH_URL_SSH },
        { "ssh://ghe.example.com/o/r/", "ghe.example.com", "o", "r", 0, GH_URL_SSH },
        { "git://github.com/o/r.git", "github.com", "o", "r", 0, GH_URL_GIT },
        { "git://ghe.example.com:9418/o/r", "ghe.example.com", "o", "r", 9418, GH_URL_GIT },
        { "  https://github.com/o/r.git\r\n", "github.com", "o", "r", 0, GH_URL_HTTPS },
    };
    for (const Case& c : cases) {
        GhRemoteUrl u;
        const bool ok = gh_remote_url_parse(c.url, &u);
        CHECKF(ok, "parse failed: %s", c.url);
        if (!ok) continue;
        CHECKF(!strcmp(u.host, c.host), "%s: host %s, want %s", c.url, u.host, c.host);
        CHECKF(!strcmp(u.owner, c.owner), "%s: owner %s, want %s", c.url, u.owner, c.owner);
        CHECKF(!strcmp(u.name, c.name), "%s: name %s, want %s", c.url, u.name, c.name);
        CHECKF(u.port == c.port, "%s: port %u, want %u", c.url, u.port, c.port);
        CHECKF(u.kind == c.kind, "%s: kind %u, want %u", c.url, u.kind, c.kind);
    }
}

TEST(test_gh_url_parse_invalid, "gh url parse rejects non-repo urls") {
    const char* bad[] = {
        "",
        "   ",
        "https://github.com/o",
        "https://github.com/",
        "https://github.com",
        "https://github.com/o/r/tree/main",
        "https://github.com/o/r/pull/1",
        "https://github.com//r",
        "https://github.com/o/..",
        "https://github.com/o/.",
        "https://github.com/o/.git",
        "https://github.com/-o/r",
        "https://github.com/o/r r",
        "https://github.com/o/r\\x",
        "https://github.com/o%2Fx/r",
        "https://github.com:99999/o/r",
        "https://github.com:0/o/r",
        "https://github.com:/o/r",
        "https://evil.example#@github.com/o/r",      // git / curl: host evil.example
        "https://evil.example?@github.com/o/r",
        "ssh://evil.example#@github.com/o/r",
        "https://github.com:ab/o/r",
        "https://[::1]/o/r",
        "https://evil@/o/r",
        "https://exa_mple.com/o/r",
        "https://.github.com/o/r",
        "https://github..com/o/r",
        "file:///c/repo",
        "ftp://github.com/o/r",
        "C:/src/repo",
        "C:\\src\\repo",
        "c:o/r",
        "/home/x/repo",
        "../repo",
        "repo",
        "git@github.com:o",
        "git@github.com:o/r/x",
        "git@:o/r",
        "host/path:o/r",
        "https://",
        "ssh://",
        "ssh://git@github.com",
    };
    for (const char* url : bad) {
        GhRemoteUrl u;
        CHECKF(!gh_remote_url_parse(url, &u), "accepted: '%s' -> %s %s/%s", url, u.host, u.owner, u.name);
        CHECK(u.host[0] == 0 && u.owner[0] == 0);
    }
    GhRemoteUrl u;
    CHECK(!gh_remote_url_parse(nullptr, &u));
    // Too long for the fixed fields / name rules.
    char long_url[400] = "https://github.com/o/";
    memset(long_url + strlen(long_url), 'a', 150);
    CHECK(!gh_remote_url_parse(long_url, &u));
}

TEST(test_gh_url_build, "gh url clone / web urls") {
    char buf[512];
    CHECK(gh_url_https_clone(nullptr, "o", "r", buf, sizeof(buf)) && !strcmp(buf, "https://github.com/o/r.git"));
    CHECK(gh_url_ssh_clone(nullptr, "o", "r", buf, sizeof(buf)) && !strcmp(buf, "git@github.com:o/r.git"));
    CHECK(gh_url_html("", "o", "r", buf, sizeof(buf)) && !strcmp(buf, "https://github.com/o/r"));
    CHECK(gh_url_https_clone("ghe.example.com", "team", "svc", buf, sizeof(buf)) &&
          !strcmp(buf, "https://ghe.example.com/team/svc.git"));
    CHECK(gh_url_html("ghe.example.com:8443", "team", "svc", buf, sizeof(buf)) &&
          !strcmp(buf, "https://ghe.example.com:8443/team/svc"));
    CHECK(!gh_url_ssh_clone("ghe.example.com:8443", "team", "svc", buf, sizeof(buf)));
    CHECK(!gh_url_https_clone(nullptr, "o/x", "r", buf, sizeof(buf)));
    CHECK(!gh_url_https_clone(nullptr, "o", "..", buf, sizeof(buf)));
    CHECK(!gh_url_https_clone("bad host", "o", "r", buf, sizeof(buf)));
    CHECK(!gh_url_https_clone(nullptr, "o", "r", buf, 10));      // doesn't fit
    // Round trip: built URLs parse back.
    GhRemoteUrl u;
    CHECK(gh_url_ssh_clone("ghe.example.com", "team", "svc", buf, sizeof(buf)) && gh_remote_url_parse(buf, &u) &&
          !strcmp(u.host, "ghe.example.com") && !strcmp(u.owner, "team") && !strcmp(u.name, "svc"));
}

TEST(test_gh_url_compare, "gh url compare url encoding") {
    char buf[1024];
    CHECK(gh_url_compare(nullptr, "base-o", "repo", "main", "fork-o", "feature/x", buf, sizeof(buf)));
    CHECKF(!strcmp(buf, "https://github.com/base-o/repo/compare/main...fork-o:feature/x?expand=1"), "%s", buf);
    CHECK(gh_url_compare("ghe.example.com", "o", "r", "release/1.0", "me", "feat/x+y&z#1 \xC3\xBC%", buf, sizeof(buf)));
    CHECKF(!strcmp(buf, "https://ghe.example.com/o/r/compare/release/1.0...me:feat/x%2By%26z%231%20%C3%BC%25?expand=1"),
           "%s", buf);
    CHECK(!gh_url_compare(nullptr, "o", "r", "", "me", "b", buf, sizeof(buf)));
    CHECK(!gh_url_compare(nullptr, "o", "r", "main", "me", "", buf, sizeof(buf)));
    CHECK(!gh_url_compare(nullptr, "o", "r", "main", "m:e", "b", buf, sizeof(buf)));
    CHECK(!gh_url_compare(nullptr, "o", "r", "main", "me", "b", buf, 20));
    char enc[64];
    CHECK(gh_url_encode("a/b c", false, enc, sizeof(enc)) && !strcmp(enc, "a%2Fb%20c"));
    CHECK(gh_url_encode("a/b~-._", true, enc, sizeof(enc)) && !strcmp(enc, "a/b~-._"));
    CHECK(gh_url_encode("", true, enc, sizeof(enc)) && enc[0] == 0);
    CHECK(!gh_url_encode("{x}", false, enc, 6));
    CHECK(gh_url_encode("{branch}", false, enc, sizeof(enc)) && !strcmp(enc, "%7Bbranch%7D"));
}

TEST(test_gh_url_validators, "gh url name validators") {
    CHECK(gh_valid_owner("octo-cat") && gh_valid_owner("a") && gh_valid_owner("emu_user"));
    CHECK(!gh_valid_owner("") && !gh_valid_owner(nullptr) && !gh_valid_owner("-x") && !gh_valid_owner("a/b") &&
          !gh_valid_owner("a b") && !gh_valid_owner("{owner}"));
    CHECK(gh_valid_name("r.git-x_1") && !gh_valid_name(".") && !gh_valid_name("..") && !gh_valid_name("a?b"));
    CHECK(gh_valid_host("github.com") && gh_valid_host("GHE.Example.com:8443") && gh_valid_host("localhost"));
    CHECK(!gh_valid_host("") && !gh_valid_host("a b") && !gh_valid_host("h:0") && !gh_valid_host("h:") &&
          !gh_valid_host("-h.com") && !gh_valid_host("h.com.") && !gh_valid_host("user@h.com"));
}
