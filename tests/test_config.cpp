#include "test.h"
#include "git/config.h"
#include <string.h>

#define LIT(s) s, (u32)(sizeof(s) - 1)

TEST(test_config_key_valid, "config: key validation") {
    CHECK(git_config_key_valid("user.name"));
    CHECK(git_config_key_valid("remote.my fork.url"));
    CHECK(git_config_key_valid("branch.feature/x.remote"));
    CHECK(!git_config_key_valid("-c.x"));
    CHECK(!git_config_key_valid("nodot"));
    CHECK(!git_config_key_valid("a."));
    CHECK(!git_config_key_valid(".a"));
    CHECK(!git_config_key_valid("a.b\nc.d"));
    CHECK(!git_config_key_valid(""));
    CHECK(!git_config_key_valid(nullptr));
}

TEST(test_config_get_set_unset, "config: get / set / unset local and global") {
    char dir[1024];
    test_repo("config_repo", false, dir, sizeof(dir));
    char buf[256];
    bool found = true;
    Err err;
    CHECKF(git_config_get(dir, GIT_CONFIG_EFFECTIVE, "lwgh.test", buf, sizeof(buf), &found, &err), "%s", err.msg);
    CHECK(!found && buf[0] == 0);

    const char* value = "-starts with dash, \xc3\xbcnicode = \"quoted\"";
    CHECKF(git_config_set(dir, GIT_CONFIG_LOCAL, "lwgh.test", value, &err), "%s", err.msg);
    CHECK(git_config_get(dir, GIT_CONFIG_LOCAL, "lwgh.test", buf, sizeof(buf), &found, &err) && found && !strcmp(buf, value));
    CHECK(git_config_get(dir, GIT_CONFIG_EFFECTIVE, "lwgh.test", buf, sizeof(buf), &found, &err) && found && !strcmp(buf, value));
    CHECK(git_config_get(dir, GIT_CONFIG_GLOBAL, "lwgh.test", buf, sizeof(buf), &found, &err) && !found);

    // multi-line values survive (-z)
    CHECK(git_config_set(dir, GIT_CONFIG_LOCAL, "lwgh.multi", "line 1\nline 2", &err));
    CHECK(git_config_get(dir, GIT_CONFIG_LOCAL, "lwgh.multi", buf, sizeof(buf), &found, &err) && !strcmp(buf, "line 1\nline 2"));

    char small[8];
    CHECK(!git_config_get(dir, GIT_CONFIG_LOCAL, "lwgh.test", small, sizeof(small), &found, &err));
    CHECKF(strstr(err.msg, "too long") != nullptr, "%s", err.msg);

    CHECK(git_config_unset(dir, GIT_CONFIG_LOCAL, "lwgh.test", &err));
    CHECK(git_config_get(dir, GIT_CONFIG_LOCAL, "lwgh.test", buf, sizeof(buf), &found, &err) && !found);
    CHECKF(git_config_unset(dir, GIT_CONFIG_LOCAL, "lwgh.test", &err), "unset of a missing key: %s", err.msg);

    // multi-valued key: unset removes all
    test_git(dir, "config", "--add", "lwgh.many", "a", nullptr);
    test_git(dir, "config", "--add", "lwgh.many", "b", nullptr);
    CHECK(git_config_get(dir, GIT_CONFIG_LOCAL, "lwgh.many", buf, sizeof(buf), &found, &err) && !strcmp(buf, "b"));
    CHECK(git_config_unset(dir, GIT_CONFIG_LOCAL, "lwgh.many", &err));
    CHECK(git_config_get(dir, GIT_CONFIG_LOCAL, "lwgh.many", buf, sizeof(buf), &found, &err) && !found);

    // Global goes to the isolated test gitconfig (GIT_CONFIG_GLOBAL), never the user's.
    CHECKF(git_config_set(nullptr, GIT_CONFIG_GLOBAL, "lwghtest.globalkey", "g", &err), "%s", err.msg);
    CHECK(git_config_get(dir, GIT_CONFIG_EFFECTIVE, "lwghtest.globalkey", buf, sizeof(buf), &found, &err) && found && !strcmp(buf, "g"));
    CHECK(git_config_unset(nullptr, GIT_CONFIG_GLOBAL, "lwghtest.globalkey", &err));
    CHECK(git_config_get(dir, GIT_CONFIG_EFFECTIVE, "lwghtest.globalkey", buf, sizeof(buf), &found, &err) && !found);

    CHECK(!git_config_set(dir, GIT_CONFIG_LOCAL, "--bad", "x", &err));
    CHECK(!git_config_get(dir, GIT_CONFIG_LOCAL, "bad", buf, sizeof(buf), &found, &err));
    CHECK(!git_config_get("Z:\\no\\such\\repo", GIT_CONFIG_LOCAL, "a.b", buf, sizeof(buf), &found, &err) && err.msg[0]);
}

TEST(test_config_identity, "config: user.name / user.email") {
    GitIdentity id;
    git_identity_parse(LIT("user.name\nFirst\0user.email\na@x\0user.name\nZo\xc3\xab Second\0other.key\nv\0user.email\0"), &id);
    CHECK(!strcmp(id.name, "Zo\xc3\xab Second") && !strcmp(id.email, ""));
    git_identity_parse("", 0, &id);
    CHECK(!id.name[0] && !id.email[0]);

    char dir[1024];
    test_repo("config_identity", false, dir, sizeof(dir));
    Err err;
    CHECKF(git_identity(dir, &id, &err), "%s", err.msg);
    CHECK(!id.name[0] && !id.email[0]);       // the test gitconfig has no [user]
    test_git(dir, "config", "user.name", "Zo\xc3\xab Writer", nullptr);
    test_git(dir, "config", "user.email", "zoe@example.com", nullptr);
    CHECK(git_identity(dir, &id, &err) && !strcmp(id.name, "Zo\xc3\xab Writer") && !strcmp(id.email, "zoe@example.com"));
}

TEST(test_config_remotes, "config: remotes with fetch / push URLs") {
    static const char canned[] =
        "origin\thttps://a/b.git (fetch)\norigin\tgit@a:b.git (push)\r\n"
        "partial\thttps://x/y (fetch) [blob:none]\npartial\thttps://x/y (push)\n"
        "fetchonly\thttps://f/g (fetch)\n"
        "bad line\n\n\tno name (fetch)\n";
    GitRemotes rs = {};
    Err err;
    CHECK(!git_remotes_parse(LIT(canned), &rs, &err));
    CHECK(rs.remotes.count == 3);
    u32 i = git_remotes_find(&rs, "origin");
    CHECK(i != ~0u && !strcmp(git_remotes_str(&rs, rs.remotes.data[i].fetch_url), "https://a/b.git") &&
          !strcmp(git_remotes_str(&rs, rs.remotes.data[i].push_url), "git@a:b.git"));
    i = git_remotes_find(&rs, "partial");
    CHECK(i != ~0u && !strcmp(git_remotes_str(&rs, rs.remotes.data[i].fetch_url), "https://x/y"));
    i = git_remotes_find(&rs, "fetchonly");
    CHECK(i != ~0u && !strcmp(git_remotes_str(&rs, rs.remotes.data[i].push_url), "https://f/g"));
    git_remotes_free(&rs);

    char dir[1024];
    test_repo("config_remotes", false, dir, sizeof(dir));
    CHECK(git_remotes(dir, &rs, &err) && rs.remotes.count == 0);
    git_remotes_free(&rs);
    test_git(dir, "remote", "add", "origin", "https://example.com/o/r.git", nullptr);
    test_git(dir, "remote", "set-url", "--push", "origin", "git@example.com:o/r.git", nullptr);
    test_git(dir, "config", "url.https://github.com/.insteadOf", "gh:", nullptr);
    test_git(dir, "remote", "add", "upstream", "gh:parent/r", nullptr);
    CHECKF(git_remotes(dir, &rs, &err), "%s", err.msg);
    CHECK(rs.remotes.count == 2);
    i = git_remotes_find(&rs, "origin");
    CHECK(i != ~0u && !strcmp(git_remotes_str(&rs, rs.remotes.data[i].fetch_url), "https://example.com/o/r.git") &&
          !strcmp(git_remotes_str(&rs, rs.remotes.data[i].push_url), "git@example.com:o/r.git"));
    i = git_remotes_find(&rs, "upstream");
    CHECKF(i != ~0u && !strcmp(git_remotes_str(&rs, rs.remotes.data[i].fetch_url), "https://github.com/parent/r"), "%s",
           i != ~0u ? git_remotes_str(&rs, rs.remotes.data[i].fetch_url) : "");
    git_remotes_free(&rs);
}
