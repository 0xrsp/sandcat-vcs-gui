#pragma once
// git configuration: get / set / unset one key (`git config [--local|--global] -z --get` / `<key> <value>` /
// `--unset-all`; exit code 1 / 5 = not set, not an error), the effective user.name / user.email
// (`git config -z --get-regexp`), and the remotes with their fetch / push URLs (`git remote -v`, so `insteadOf`
// rewrites are applied as git applies them).
#include "git/repo.h"

enum GitConfigScope : u8 {
    GIT_CONFIG_EFFECTIVE,   // what git uses here (all files; read only)
    GIT_CONFIG_LOCAL,       // the repository's .git/config
    GIT_CONFIG_GLOBAL,      // the user's ~/.gitconfig (repo may be null)
};

// Looks up `key` ("user.name", "remote.origin.url", "branch.my/feature.remote"). *found = false when unset (that is
// not a failure). Fails when the value doesn't fit in out[cap].
bool git_config_get(const char* repo, u8 scope, const char* key, char* out, u32 cap, bool* found, Err* err);
bool git_config_set(const char* repo, u8 scope, const char* key, const char* value, Err* err);
// Removes every value of key; a key that isn't set is not an error. Scope must be local or global.
bool git_config_unset(const char* repo, u8 scope, const char* key, Err* err);
// Rejects keys git would read as an option or that can't be a key (no '.', control characters, leading '-').
bool git_config_key_valid(const char* key);

struct GitIdentity {
    char name[512];         // "" when unset
    char email[512];
};
// Effective user.name / user.email for commits in repo (repo null: global only).
bool git_identity(const char* repo, GitIdentity* out, Err* err);
// Parses `git config -z --get-regexp` output ("key\nvalue\0" records) for user.name / user.email (last value wins).
void git_identity_parse(const char* data, u32 len, GitIdentity* out);

struct GitRemote {
    u32 name;               // text offsets
    u32 fetch_url;
    u32 push_url;           // same as fetch_url unless pushurl / pushInsteadOf differ
};

struct GitRemotes {
    Vec<GitRemote> remotes; // config order
    Vec<char> text;
};
inline const char* git_remotes_str(const GitRemotes* r, u32 off) { return git_text_get(&r->text, off); }
bool git_remotes(const char* repo, GitRemotes* out, Err* err);
// Parses `git remote -v` ("name\turl (fetch)" / "(push)" lines; first URL of each kind wins).
bool git_remotes_parse(const char* data, u32 len, GitRemotes* out, Err* err);
u32 git_remotes_find(const GitRemotes* r, const char* name);    // index or ~0u
void git_remotes_free(GitRemotes* r);
