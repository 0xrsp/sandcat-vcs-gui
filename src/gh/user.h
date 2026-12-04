#pragma once
// The signed-in GitHub user: `gh api user` -> login, name, id, public email, profile URL; plus the noreply address
// GitHub attributes commits to (`<id>+<login>@users.noreply.github.com`, Enterprise `@users.noreply.<host>`).
#include "core/err.h"
#include <atomic>

struct GhUser {
    u64 id;                 // 0 if missing
    char login[128];
    char name[256];         // "" when not set
    char email[256];        // public email; "" when hidden (null)
    char html_url[512];
};

bool gh_user_get(const char* host, std::atomic<bool>* cancel, GhUser* out, Err* err);
bool gh_user_parse(const char* json, u32 len, GhUser* out, Err* err);       // exposed for tests
// host null / "" = github.com. False without login / id or when it doesn't fit.
bool gh_user_noreply_email(const GhUser* u, const char* host, char* out, u32 cap);
