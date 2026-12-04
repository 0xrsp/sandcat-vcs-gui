#pragma once
// GitHub remote URLs (no gh call): parse a git remote URL into host / owner / name, build clone / web / compare URLs.
// Accepted forms (docs/DESIGN.md §6.3):
//     https://[user[:pass]@]host[:port]/owner/name[.git][/]     (also http://; ?query / #fragment ignored)
//     [user@]host:owner/name[.git][/]                         (scp-like; one-letter hosts are Windows drives)
//     ssh://[user@]host[:port]/owner/name[.git][/]            (also git+ssh:// and ssh+git://)
//     git://host[:port]/owner/name[.git][/]
// Anything else (local paths, extra path segments such as /tree/main, bad characters) is rejected.
#include "core/types.h"

enum GhUrlKind : u8 { GH_URL_HTTPS, GH_URL_HTTP, GH_URL_SSH, GH_URL_SCP, GH_URL_GIT };

struct GhRemoteUrl {
    char host[256];         // lowercase, without user / port; ssh.github.com (SSH over 443) -> github.com
    char owner[128];
    char name[128];         // without .git
    u16 port;               // 0 = default
    u8 kind;                // GhUrlKind
};

// False when `url` isn't a recognisable owner/name URL (out is zeroed then).
bool gh_remote_url_parse(const char* url, GhRemoteUrl* out);
inline bool gh_url_is_https(const GhRemoteUrl* u) { return u->kind == GH_URL_HTTPS; }

// Name rules (GitHub's, slightly widened for Enterprise): owner [A-Za-z0-9-_.], 1..100 chars; repository name
// [A-Za-z0-9-_.], 1..100 chars, not "." / "..". Everything that goes into an API path is checked with these.
bool gh_valid_owner(const char* s);
bool gh_valid_name(const char* s);
bool gh_valid_host(const char* s);      // [a-z0-9.-] labels (case-insensitive), optional ":port"

// Percent-encodes everything but [A-Za-z0-9-._~] (and '/' when keep_slash). False when it doesn't fit.
bool gh_url_encode(const char* s, bool keep_slash, char* out, u32 cap);

// host null / "" = github.com. False when an argument is invalid or the result doesn't fit.
bool gh_url_https_clone(const char* host, const char* owner, const char* name, char* out, u32 cap);   // https://host/o/n.git
bool gh_url_ssh_clone(const char* host, const char* owner, const char* name, char* out, u32 cap);     // git@host:o/n.git
bool gh_url_html(const char* host, const char* owner, const char* name, char* out, u32 cap);          // https://host/o/n
// "Create pull request": https://host/{base_owner}/{name}/compare/{base}...{head_owner}:{branch}?expand=1
// (base / branch percent-encoded, '/' kept).
bool gh_url_compare(const char* host, const char* base_owner, const char* name, const char* base,
                    const char* head_owner, const char* branch, char* out, u32 cap);
