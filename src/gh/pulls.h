#pragma once
// The open pull request of a branch: `GET repos/{o}/{r}/pulls?head={head_owner}:{branch}&state=open` -> the newest
// one (number, title, URL, base, draft). "Create pull request" is a browser link: gh_url_compare (gh/remote_url.h).
#include "core/err.h"
#include <atomic>

struct GhPull {
    bool found;             // false: no open pull request for that head
    bool draft;
    u64 number;
    char title[512];
    char html_url[512];
    char base_ref[256];     // the branch it merges into
    char base_owner[128];   // owner of the base repository
    char head_ref[256];
    char head_owner[128];
};

// owner/name = the base repository (upstream for forks); head_owner null / "" = owner.
bool gh_pull_for_branch(const char* host, const char* owner, const char* name, const char* head_owner,
                        const char* branch, std::atomic<bool>* cancel, GhPull* out, Err* err);
bool gh_pulls_parse(const char* json, u32 len, GhPull* out, Err* err);   // exposed for tests (first entry wins)
