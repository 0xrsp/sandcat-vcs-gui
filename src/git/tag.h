#pragma once
// Tag operations (listing is git/refs.h): `git tag [-a -F -] <name> <rev>` (annotated message via stdin),
// `git tag -d`, and the network side: `git push <remote> refs/tags/<name>` / `:refs/tags/<name>`.
#include "git/remote.h"

struct GitTagOpts {
    const char* name;
    const char* rev;            // null = HEAD
    const char* message;        // null / "" = lightweight tag; else annotated (`-a -F -`, message on stdin)
    bool force;                 // -f: move an existing tag (else GF_EXISTS)
};

bool git_tag_create(const char* repo, const GitTagOpts* o, GitOpResult* out, Err* err);
// `git tag -d -- <name>`.
bool git_tag_delete(const char* repo, const char* name, GitOpResult* out, Err* err);
// `git push --porcelain --progress -- <remote> refs/tags/<name>:refs/tags/<name>`. Exists remotely with another
// target -> GF_REJECTED.
bool git_tag_push(const char* repo, const char* remote, const char* name, const GitNetOpts* net, GitOpResult* out,
                  Err* err);
// `git push --porcelain --progress -- <remote> :refs/tags/<name>`.
bool git_tag_delete_remote(const char* repo, const char* remote, const char* name, const GitNetOpts* net,
                           GitOpResult* out, Err* err);
