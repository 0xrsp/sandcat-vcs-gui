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
    u32 timeout_ms;                     // 0 = default (60 s; none with new_console)
    const char* host;                   // GH_HOST for Enterprise hosts; null = github.com
    // Interactive run (gh auth login) in its own visible console: no capture, prompts enabled, no default timeout.
    bool new_console;
    u64 max_stdout;                     // 0 = no limit; else ProcOpts.max_stdout (stopped: r->out_limited)
};

// Runs gh with GH_PROMPT_DISABLED=1 (not with new_console), GH_NO_UPDATE_NOTIFIER=1, NO_COLOR=1, GH_PAGER=cat,
// CLICOLOR=0.
bool gh_run(const GhRun* g, ProcResult* r);

// The git credential helper string that makes git ask gh for `host`'s token: `!'C:/.../gh.exe' auth git-credential`.
// False when gh isn't available.
bool gh_git_credential(char* out, u32 cap);
// The same for a given gh.exe path (single-quoted for git's sh, `'` -> `'\''`); false when it doesn't fit.
bool gh_credential_helper_for(const char* exe, char* out, u32 cap);

// The message of a failed gh run (stderr trimmed, or r->error).
void gh_error_text(const ProcResult* r, char* out, u32 cap);
void gh_err(Err* err, const ProcResult* r);     // err->msg = gh_error_text(r); no-op when err is null

// ---- `gh api` helpers shared by gh/auth, user, repos, checks, pulls ----

struct GhApiCall {
    const char* host;                   // null / "" = github.com (passed as --hostname and GH_HOST)
    const char* method;                 // null = GET
    const char* path;                   // "repos/o/r/..." with every user-supplied part validated / URL-encoded
    bool paginate;                      // --paginate: pages come back to back (gh_json_next_value)
    const u8* body;                     // JSON request body (--input -), null = none
    u64 body_size;
    std::atomic<bool>* cancel;
    u32 timeout_ms;                     // 0 = 60 s (180 s with paginate)
    u64 max_stdout;                     // 0 = GH_API_MAX_BYTES (GH_API_MAX_PAGINATED with paginate)
};
constexpr u64 GH_API_MAX_BYTES = 16ull << 20;          // one response (a hostile host can't fill our memory)
constexpr u64 GH_API_MAX_PAGINATED = 128ull << 20;     // all pages (~20k repositories of the clone list)

// Runs `gh api [--hostname H] [--method M] [--paginate] [--input -] <path>`. True on exit code 0. *http_status
// (optional) = the status gh printed on failure ("... (HTTP 404)"), 0 when unknown / success. Output over the limit
// stops gh: false with r->out_limited and "output larger than N bytes" (gh_error_text).
bool gh_api(const GhApiCall* c, ProcResult* r, u32* http_status);
// "gh: Not Found (HTTP 404)" -> 404 (last "(HTTP nnn)" in stderr); 0 when absent.
u32 gh_http_status(const ProcResult* r);

// Iterates the top-level JSON values of a buffer: `--paginate` prints pages back to back (`{...}{...}`; older gh
// versions also `[...][...]`; gh 2.103 merges arrays into one). From *pos: returns false at the end, else the
// value's [start, end) (an unterminated value runs to len; json_parse then reports it). Always advances.
bool gh_json_next_value(const char* text, u32 len, u32* pos, u32* start, u32* end);

// String table of flat results: offset 0 is "" (the first call seeds the leading NUL). Returns the offset of a
// copy of s (null -> 0).
u32 gh_text_add(Vec<char>* text, const char* s);
// Copies s into a fixed buffer, truncated at a UTF-8 character boundary; always NUL-terminated.
void gh_copy(char* dst, u32 cap, const char* src);
// "2026-01-02T03:04:05Z" (or with +hh:mm / fraction) -> Unix seconds; 0 when malformed / empty.
i64 gh_parse_time(const char* iso);
