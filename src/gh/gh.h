#pragma once
// gh.exe front end (docs/DESIGN.md §6.3). The GitHub CLI holds the login (`gh auth login`); this app never sees or
// stores a token. API calls are `gh api ...` / `gh repo ... --json ...` children whose JSON is parsed with core/json.h.
// Git network commands against GitHub hosts use gh as their credential helper for that one call (gh_git_credential
// -> GitRun.cred_host / cred_helper), so pushes use the same account as the API without editing the user's config.
#include "core/err.h"
#include "core/proc.h"

struct GhEnv {
    char exe[1024];         // UTF-8 path of gh.exe
    u32 version[3];
    bool ok;                // found (sign-in state is separate: gh/auth.h)
    char error[256];
};
extern GhEnv g_gh;

// Finds gh (override path if non-empty, else PATH) and reads `gh --version`.
bool gh_env_init(const char* exe_override);

struct GhRun {
    const char* cwd;                    // null = inherit (gh uses it only for repo auto-detection; we pass -R instead)
    const char* const* args;            // after "gh"
    u32 arg_count;
    const u8* stdin_data;               // e.g. `gh api --input -`
    u64 stdin_size;
    std::atomic<bool>* cancel;
    u32 timeout_ms;                     // 0 = default (60 s)
    const char* host;                   // GH_HOST for Enterprise hosts; null = github.com
};

// Runs gh with GH_PROMPT_DISABLED=1, GH_NO_UPDATE_NOTIFIER=1, NO_COLOR=1, GH_PAGER=cat, CLICOLOR=0.
bool gh_run(const GhRun* g, ProcResult* r);

// The git credential helper string that makes git ask gh for `host`'s token: `!"C:/.../gh.exe" auth git-credential`.
// False when gh isn't available.
bool gh_git_credential(char* out, u32 cap);

// The message of a failed gh run (stderr trimmed, or r->error).
void gh_error_text(const ProcResult* r, char* out, u32 cap);
void gh_err(Err* err, const ProcResult* r);     // err->msg = gh_error_text(r); no-op when err is null
