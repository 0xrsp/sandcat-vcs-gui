// ghl_hosts: the hosts the clone / publish dialogs offer (github.com first, then Enterprise hosts from gh auth status).
#include "test.h"
#include "app/github_logic.h"
#include <string.h>

TEST(test_ghl_hosts, "github hosts for clone / publish: github.com first, enterprise hosts once") {
    char hosts[GHL_HOSTS_MAX][256];
    CHECK(ghl_hosts(nullptr, hosts, GHL_HOSTS_MAX) == 1 && !strcmp(hosts[0], "github.com"));
    CHECK(ghl_hosts(nullptr, hosts, 0) == 0);

    static const char json[] =
        "{\"hosts\":{"
        "\"ghe.example.com\":[{\"state\":\"success\",\"active\":true,\"host\":\"ghe.example.com\",\"login\":\"a\"},"
        "{\"state\":\"success\",\"active\":false,\"host\":\"ghe.example.com\",\"login\":\"b\"}],"
        "\"github.com\":[{\"state\":\"success\",\"active\":true,\"host\":\"github.com\",\"login\":\"c\"}],"
        "\"GHE.other.org\":[{\"state\":\"error\",\"active\":true,\"host\":\"GHE.other.org\",\"login\":\"d\"}]}}";
    GhAuthStatus st = {};
    Err err = {};
    CHECKF(gh_auth_parse_json(json, (u32)strlen(json), &st, &err), "%s", err.msg);
    const u32 n = ghl_hosts(&st, hosts, GHL_HOSTS_MAX);
    CHECKF(n == 3, "%u hosts", n);
    CHECK(!strcmp(hosts[0], "github.com"));
    bool ghe = false, other = false;
    for (u32 i = 1; i < n; ++i) {
        ghe |= !strcmp(hosts[i], "ghe.example.com");
        other |= !strcmp(hosts[i], "GHE.other.org");
    }
    CHECK(ghe && other);
    CHECK(ghl_hosts(&st, hosts, 2) == 2);       // capped
    gh_auth_free(&st);
}
