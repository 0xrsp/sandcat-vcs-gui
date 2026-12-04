#pragma once
// GitHub repositories through `gh api`:
//   the user's repositories (clone dialog)  GET  user/repos?per_page=100&affiliation=owner,collaborator,organization_member&sort=pushed  (--paginate)
//   one repository                          GET  repos/{owner}/{name}
//   the user's organizations                GET  user/orgs?per_page=100  (--paginate)
//   create a repository                     POST user/repos | orgs/{org}/repos  {name, description, private, auto_init:false}
//   fork                                    POST repos/{owner}/{name}/forks  {organization?}, then GET the fork until it exists
// Every field of GitHub's JSON may be missing / null / of the wrong type: such fields come back empty / false.
#include "core/err.h"
#include "core/vec.h"
#include <atomic>

// ---- list (flat table) ----

struct GhRepo {
    u32 full_name;          // offsets into GhRepoList.text
    u32 owner;
    u32 name;
    u32 description;
    u32 clone_url;          // https
    u32 ssh_url;
    u32 html_url;
    u32 default_branch;
    u32 pushed_at;          // ISO 8601 as GitHub sent it
    i64 pushed_unix;        // 0 when unknown
    bool is_private;
    bool fork;
    bool archived;
};

struct GhRepoList {
    Vec<GhRepo> repos;
    Vec<char> text;         // offset 0 = ""
};

inline const char* gh_repo_str(const GhRepoList* l, u32 off) { return off && off < l->text.count ? l->text.data + off : ""; }
void gh_repo_list_free(GhRepoList* l);

// limit 0 = all (paginated); otherwise at most `limit` of the most recently pushed.
bool gh_repos_list(const char* host, u32 limit, std::atomic<bool>* cancel, GhRepoList* out, Err* err);
// Appends the repositories of `--paginate` output (one or more JSON arrays, possibly back to back).
bool gh_repos_parse(const char* json, u32 len, GhRepoList* out, Err* err);

// ---- one repository ----

struct GhRepoRef {
    char full_name[256];
    char owner[128];
    char name[128];
    char clone_url[512];
    char ssh_url[512];
    char html_url[512];
    char default_branch[256];
};

struct GhRepoInfo {
    GhRepoRef repo;
    GhRepoRef parent;       // the fork's parent (empty unless has_parent)
    char description[512];
    char visibility[16];    // "public" / "private" / "internal" ("" if missing)
    bool has_parent;
    bool fork;
    bool is_private;
    bool archived;
    bool perm_admin, perm_push, perm_pull;     // the user's permissions (false when absent)
};

bool gh_repo_info(const char* host, const char* owner, const char* name, std::atomic<bool>* cancel, GhRepoInfo* out,
                  Err* err);
bool gh_repo_info_parse(const char* json, u32 len, GhRepoInfo* out, Err* err);

// ---- organizations ----

struct GhOrgList {
    Vec<u32> logins;        // offsets into text
    Vec<char> text;
};
inline const char* gh_org_str(const GhOrgList* l, u32 off) { return off && off < l->text.count ? l->text.data + off : ""; }
void gh_org_list_free(GhOrgList* l);
bool gh_orgs_list(const char* host, std::atomic<bool>* cancel, GhOrgList* out, Err* err);
bool gh_orgs_parse(const char* json, u32 len, GhOrgList* out, Err* err);

// ---- writes (the GUI asks first; never called by tests) ----

// org null / "" = the user's own account. Empty repository (auto_init false) -> *out (clone_url, html_url, ...).
bool gh_repo_create(const char* host, const char* org, const char* name, const char* description, bool is_private,
                    std::atomic<bool>* cancel, GhRepoInfo* out, Err* err);
// Forks owner/name (into org when given) and waits until the fork answers GET (polled every second up to
// timeout_ms, 0 = 120 s; cancellable). *out = the fork (GitHub may pick another name when one is taken).
bool gh_repo_fork(const char* host, const char* owner, const char* name, const char* org, u32 timeout_ms,
                  std::atomic<bool>* cancel, GhRepoInfo* out, Err* err);
// The JSON body of a create request (exposed for tests).
void gh_repo_create_body(const char* name, const char* description, bool is_private, Vec<char>* out);
