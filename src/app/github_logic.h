#pragma once
// GitHub logic of the toolbar without ImGui (workstream H, github_ui.cpp / dialog_publish.cpp / dialog_clone.cpp):
// pull request targets per fork behaviour, the parent remote URL of a fork, the CI checks poll rule and texts, and
// the gh task bodies (clone follow-up for forks, publish = create + remote + push, sign-in). Tested in
// tests/test_toolbar_logic.cpp (the GitHub calls themselves only with local fakes: nothing here is called on GitHub
// by the tests).
#include "app/toolbar_logic.h"
#include "gh/auth.h"
#include "gh/checks.h"
#include "gh/remote_url.h"
#include "gh/repos.h"

// ---- pull requests -------------------------------------------------------------------------------------------------

struct GhlPrTarget {
    char host[256];
    char base_owner[128];       // repository the pull request goes to
    char name[128];
    char base_branch[256];      // its default branch
    char head_owner[128];       // owner of the branch's repository (origin)
    bool to_parent;             // a fork contributing to its parent
};
// Base = the parent (fork with behaviour "parent") or origin itself; head = origin's owner. info may be null (origin
// only: base branch "" = GitHub's default). False when origin isn't a parsed GitHub URL.
bool ghl_pr_target(const GhRemoteUrl* origin, const GhRepoInfo* info, u8 fork_behavior, GhlPrTarget* out);
// The compare URL that opens "Open a pull request" for branch. base_branch "" uses the default branch of origin's
// info or "main".
bool ghl_pr_compare_url(const GhlPrTarget* t, const char* branch, char* out, u32 cap);

// ---- hosts ------------------------------------------------------------------------------------------------------------------

// The GitHub hosts to offer in clone / publish: github.com first (always), then every other host gh has an account
// on (GitHub Enterprise), each once, in gh's order. Returns the count (at most cap).
constexpr u32 GHL_HOSTS_MAX = 8;
u32 ghl_hosts(const GhAuthStatus* s, char (*out)[256], u32 cap);

// ---- publish ----------------------------------------------------------------------------------------------------------------

// GitHub's repository name rule: runs of characters outside [A-Za-z0-9-_.] become '-' ("My Project!" -> "My-Project-").
const char* ghl_repo_name_sanitize(const char* in, char* out, u32 cap);

// ---- forks ----------------------------------------------------------------------------------------------------------------

// The parent's clone URL in origin's protocol and on origin's host, built from the parent's validated owner / name
// (never the API's clone_url / ssh_url: a hostile server could name a UNC path or a local transport). "" when invalid.
const char* ghl_parent_url(const char* origin_url, const GhRepoRef* parent, char* out, u32 cap);

// ---- checks ---------------------------------------------------------------------------------------------------------------

// Whether to (re)load the checks of the current sha: never loaded for it, or pending and `interval` seconds since the
// last load while the window is active.
bool ghl_checks_due(bool have_for_sha, u8 aggregate, bool loading, bool window_active, f64 now, f64 last, f64 interval);
// "2 of 3 checks passed", "1 check failed", "3 checks running", "No checks" ...
const char* ghl_checks_summary(const GhChecks* c, char* buf, u32 cap);
// Duration of a check ("1m 23s", "45s", "2h 5m"; running: since started, until now_unix); "" when not started.
const char* ghl_check_duration(const char* started_iso, const char* completed_iso, i64 now_unix, char* buf, u32 cap);
// "Success", "Failed", "In progress", "Queued", "Skipped", ...
const char* ghl_check_state_text(const GhCheck* c);

// ---- avatars (avatar.cpp) -------------------------------------------------------------------------------------------------

// https://avatars.githubusercontent.com/<login>?s=<px>. False (out = "") unless login is a GitHub login: 1-39 ASCII
// letters, digits and '-' (it comes from gh's output, and lands in a URL).
bool ghl_avatar_url(const char* login, u32 px, char* out, u32 cap);
enum GhlImageKind : u8 { GHL_IMG_NONE, GHL_IMG_PNG, GHL_IMG_JPEG, GHL_IMG_GIF };
// The format the bytes' signature names (downloaded bytes go only to that format's decoder).
u8 ghl_image_kind(const u8* p, u64 n);

// ---- task bodies ----------------------------------------------------------------------------------------------------------

struct GhlCloneFork {
    bool checked;               // origin is a GitHub repository and its info was read
    bool fork;                  // ... and it is a fork
    char parent_full_name[256];
    bool upstream_added;
    char error[512];            // the info / upstream step failed (the clone itself succeeded)
};
// After a clone: when url is a GitHub URL (github.com or a host gh has an account on) of a fork, adds + fetches the "upstream" remote of its parent.
void ghl_after_clone(const char* dir, const char* url, const TbNet* net, std::atomic<bool>* cancel, GhlCloneFork* out);

struct GhlPublishReq {
    char repo[1024];
    char host[256];
    char org[128];              // "" = the user's account
    char name[128];
    char description[512];
    bool is_private;
    bool replace_origin;
    char branch[256];           // pushed with --set-upstream ("" = no commit yet)
    TbNet net;                  // for the new repository's https host
};
// tb_publish_precheck, gh_repo_create, then tb_publish_remote with the new repository's clone URL.
bool ghl_publish(const GhlPublishReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GhRepoInfo* created,
                 GitOpResult* out, Err* err);
