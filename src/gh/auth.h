#pragma once
// GitHub CLI login state (docs/DESIGN.md §6.3): `gh auth status --json hosts` (older gh without --json: the text
// output of `gh auth status`, parsed best-effort), sign-in through `gh auth login --web` in a visible console, and the git
// credential override for remotes on hosts gh is signed in to. No token is ever requested (no --show-token).
#include "core/err.h"
#include "core/vec.h"
#include <atomic>

enum GhAuthState : u8 { GH_AUTH_OK, GH_AUTH_ERROR, GH_AUTH_TIMEOUT };

struct GhAccount {
    u32 host;               // offsets into GhAuthStatus.text
    u32 login;
    u32 token_source;       // "keyring", "oauth_token", "GH_TOKEN", ... ("" if unknown)
    u32 scopes;             // "gist, read:org, repo, workflow" ("" if unknown / fine-grained)
    u32 git_protocol;       // "https" / "ssh" / ""
    u32 error;              // gh's message for GH_AUTH_ERROR / TIMEOUT
    u8 state;               // GhAuthState
    bool active;            // the account gh uses for this host
};

struct GhAuthStatus {
    Vec<GhAccount> accounts;
    Vec<char> text;         // offset 0 = ""
};

inline const char* gh_auth_str(const GhAuthStatus* s, u32 off) { return off && off < s->text.count ? s->text.data + off : ""; }
void gh_auth_free(GhAuthStatus* s);

// All hosts (host null / "") or one host. Not signed in anywhere is success with no accounts.
bool gh_auth_status(const char* host, std::atomic<bool>* cancel, GhAuthStatus* out, Err* err);
// Parsers (exposed for tests). Append to *out.
bool gh_auth_parse_json(const char* json, u32 len, GhAuthStatus* out, Err* err);
bool gh_auth_parse_text(const char* text, u32 len, GhAuthStatus* out, Err* err);

// The active, working account on host (null / "" = github.com), or null.
const GhAccount* gh_auth_active(const GhAuthStatus* s, const char* host);
// Any account (working or not) on host.
bool gh_auth_knows_host(const GhAuthStatus* s, const char* host);
// "Is this a GitHub remote": github.com, or a host gh has an account on. host_out (optional) = the URL's host.
bool gh_auth_is_gh_url(const GhAuthStatus* s, const char* url, char* host_out, u32 host_cap);

// The GitRun.cred_host / cred_helper pair for a remote URL: filled (true) only for an https URL on the default port
// whose host has a working active gh account; false otherwise (leave GitRun.cred_* null: the user's own git setup).
// status null: queried now (one gh run; call from a worker thread).
bool gh_auth_for_url(const GhAuthStatus* status, const char* url, char* host_out, u32 host_cap, char* helper_out,
                     u32 helper_cap);

// Storage for the strings of a GitRemoteAuth filled by the overload below (keep it alive while the auth is in use).
struct GhCredBuf {
    char host[256];
    char helper[1200];
};
struct GitRemoteAuth;   // git/remote.h
// Same check, filling a GitRemoteAuth for GitNetOpts.auth: true with both members pointing into *buf when gh should
// provide the credentials; false with both null (the user's own git setup).
bool gh_auth_for_url(const GhAuthStatus* status, const char* url, GhCredBuf* buf, GitRemoteAuth* auth);

// Sign-in: runs `gh auth login --web --git-protocol https --hostname <host>` in its own console and blocks until the
// console closes (worker thread only; cancel kills it), then re-reads the status into *out. True when host then has
// a working active account; false with a message otherwise.
bool gh_auth_login(const char* host, std::atomic<bool>* cancel, GhAuthStatus* out, Err* err);
