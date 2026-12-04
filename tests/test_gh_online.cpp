// Live, read-only GitHub calls through the installed gh (GET requests only; nothing is created, forked, starred or
// modified). Run only with LWGH_ONLINE=1 and a signed-in gh; otherwise they print a skip note.
#include "test.h"
#include "core/json.h"
#include "gh/auth.h"
#include "gh/checks.h"
#include "gh/gh.h"
#include "gh/pulls.h"
#include "gh/repos.h"
#include "gh/user.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool online(const char* what) {
    const char* v = getenv("LWGH_ONLINE");
    if (!v || strcmp(v, "1") != 0) {
        if (g_verbose) printf("  skipped %s (set LWGH_ONLINE=1)\n", what);
        return false;
    }
    if (!g_gh.ok && !gh_env_init(nullptr)) {
        printf("  skipped %s: %s\n", what, g_gh.error);
        return false;
    }
    return true;
}

static bool signed_in() {
    GhAuthStatus s;
    Err err;
    const bool ok = gh_auth_status(nullptr, nullptr, &s, &err) && gh_auth_active(&s, nullptr);
    gh_auth_free(&s);
    if (!ok) printf("  skipped: gh is not signed in to github.com\n");
    return ok;
}

TEST(test_gh_online_skip_note, "gh online (note)") {
    const char* v = getenv("LWGH_ONLINE");
    if (!v || strcmp(v, "1") != 0) printf("gh online tests skipped (set LWGH_ONLINE=1 to run read-only GitHub calls)\n");
}

TEST(test_gh_online_auth_user, "gh online auth + user") {
    if (!online("auth")) return;
    GhAuthStatus s;
    Err err;
    CHECKF(gh_auth_status(nullptr, nullptr, &s, &err), "%s", err.msg);
    const GhAccount* a = gh_auth_active(&s, nullptr);
    gh_auth_free(&s);
    if (!a) {
        printf("  skipped: gh is not signed in to github.com\n");
        return;
    }
    CHECK(gh_auth_status("github.com", nullptr, &s, &err) && gh_auth_active(&s, "github.com"));
    gh_auth_free(&s);
    CHECK(gh_auth_status("nonexistent.example.com", nullptr, &s, &err) && s.accounts.count == 0);
    gh_auth_free(&s);
    char host[256], helper[1200];
    CHECK(gh_auth_for_url(nullptr, "https://github.com/cli/cli.git", host, sizeof(host), helper, sizeof(helper)) &&
          !strcmp(host, "github.com"));

    GhUser u;
    CHECKF(gh_user_get(nullptr, nullptr, &u, &err), "%s", err.msg);
    CHECK(u.login[0] && u.id > 0);
    char mail[256];
    CHECK(gh_user_noreply_email(&u, nullptr, mail, sizeof(mail)) && strstr(mail, "@users.noreply.github.com"));
}

TEST(test_gh_online_repos, "gh online repos + orgs") {
    if (!online("repos") || !signed_in()) return;
    GhRepoList l;
    Err err;
    CHECKF(gh_repos_list(nullptr, 1, nullptr, &l, &err), "%s", err.msg);
    CHECK(l.repos.count <= 1);
    if (l.repos.count) CHECK(l.repos.data[0].full_name && l.repos.data[0].clone_url);
    gh_repo_list_free(&l);

    GhRepoInfo i;
    CHECKF(gh_repo_info(nullptr, "cli", "cli", nullptr, &i, &err), "%s", err.msg);
    CHECK(!strcmp(i.repo.full_name, "cli/cli") && i.repo.default_branch[0] && !i.fork && !i.has_parent && i.perm_pull &&
          !strcmp(i.visibility, "public") && !strcmp(i.repo.clone_url, "https://github.com/cli/cli.git"));
    CHECK(!gh_repo_info(nullptr, "lwgh-no-such-owner-zz", "no-such-repo", nullptr, &i, &err) && strstr(err.msg, "404"));

    GhOrgList o;
    CHECKF(gh_orgs_list(nullptr, nullptr, &o, &err), "%s", err.msg);
    gh_org_list_free(&o);
}

TEST(test_gh_online_checks_pulls, "gh online checks + pulls") {
    if (!online("checks") || !signed_in()) return;
    GhRepoInfo i;
    Err err;
    if (!gh_repo_info(nullptr, "cli", "cli", nullptr, &i, &err)) {
        CHECKF(false, "%s", err.msg);
        return;
    }
    // Head of the default branch (GET).
    char path[300];
    snprintf(path, sizeof(path), "repos/cli/cli/commits/%s", i.repo.default_branch);
    GhApiCall c = {};
    c.path = path;
    ProcResult r;
    char sha[80] = {};
    if (gh_api(&c, &r, nullptr)) {
        JsonDoc d = {};
        if (json_parse(&d, r.out.data, r.out.count)) gh_copy(sha, sizeof(sha), json_str(&d, json_get(&d, 0, "sha")));
        json_free(&d);
    }
    proc_result_free(&r);
    CHECK(strlen(sha) == 40);

    GhChecks k;
    CHECKF(gh_checks_get(nullptr, "cli", "cli", sha, nullptr, &k, &err), "%s", err.msg);
    CHECK(k.checks.count > 0 && k.aggregate != GH_OUT_NONE);
    CHECK(k.n_failure + k.n_pending + k.n_success + k.n_neutral == k.checks.count);
    gh_checks_free(&k);
    // An unknown commit is "no checks", not an error.
    CHECKF(gh_checks_get(nullptr, "cli", "cli", "0000000000000000000000000000000000000001", nullptr, &k, &err), "%s", err.msg);
    CHECK(k.checks.count == 0 && k.aggregate == GH_OUT_NONE);
    gh_checks_free(&k);

    GhPull p;
    CHECKF(gh_pull_for_branch(nullptr, "cli", "cli", "cli", i.repo.default_branch, nullptr, &p, &err), "%s", err.msg);
    CHECK(!p.found);
}
