#pragma once
// Network helpers shared by the CLI commands that talk to remotes (fetch / pull / push / clone, branch-delete
// --remote, tag push); defined in cmd_remote.cpp.
#include "git/remote.h"

// Network options for a CLI command: live progress on stderr (unless --quiet), Ctrl+C cancels, and for https remotes
// on a host gh is signed in to, gh as the credential helper (gh_auth_for_url; unless --no-gh). remote_or_url: a
// remote name of repo, or a URL (null: no credential override).
void cli_git_net_init(GitNetOpts* net, int argc, char** argv, const char* repo, const char* remote_or_url);
// Ends the progress line (if one was printed).
void cli_git_progress_end();
