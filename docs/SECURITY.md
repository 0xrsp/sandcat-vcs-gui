# lw-gh-gui - Security notes

Review of 2026-12-04 (Phase 3, workstream P3). Regression tests: `tests/test_security.cpp` (`lw-gh-tests security`).

## Threat model

The user opens and clones repositories they don't control and pastes URLs. Untrusted:

- every file name and file content of a repository, and git output derived from it (paths, refs, tag / branch
  names from a remote, commit messages, author names, diff text);
- the network: a remote's responses (progress lines, error text), gh / GitHub API output (repository names,
  descriptions, check names and their details URLs, pull request titles);
- clone URLs typed or pasted by the user, URLs found in a repository's remotes;
- the settings ini (lower risk: the user's own file).

Out of scope by design: a repository's own git configuration, hooks, filters, `core.fsmonitor`, `core.sshCommand`
and credential helpers run exactly as git runs them in the user's terminal (same as GitHub Desktop). The app must
not add *new* ways to run repository-controlled code. A local attacker with write access to the user's files is
out of scope.

## What is defended, and where

| Area | Defence | Code |
|---|---|---|
| Option injection into git | refs / remotes / URLs starting with `-` refused (`git_arg_ok`); positionals after `--` / `--end-of-options`; path lists on stdin with `GIT_LITERAL_PATHSPECS=1` | `git/*.cpp`, `git/progress.cpp` |
| Command-running transports | `ext::` / `fd::` URLs refused for clone, remote add, set-url (`git_url_ok`); clone runs with `-c protocol.ext.allow=never` (also for `--recurse-submodules` of an untrusted repository) | `git/remote.cpp` |
| Inherited environment | `git_run` clears `GIT_DIR`, `GIT_WORK_TREE`, `GIT_INDEX_FILE`, `GIT_OBJECT_DIRECTORY`, `GIT_ALTERNATE_OBJECT_DIRECTORIES`, `GIT_COMMON_DIR`, `GIT_NAMESPACE`, `GIT_PREFIX`, `GIT_SHALLOW_FILE`, `GIT_GRAFT_FILE`, `GIT_REPLACE_REF_BASE`, `GIT_QUARANTINE_PATH`, `GIT_CONFIG`, `GIT_EXTERNAL_DIFF`, `GIT_DIFF_OPTS`, `GIT_*_PATHSPECS`, `GIT_REFLOG_ACTION` (started from a hook / alias / another repository's shell, they would redirect every call); duplicate entries: the last wins | `git/run.cpp`, `core/proc.cpp` |
| Credential helper | per-call `credential.https://<host>.helper` only for an https URL whose host gh is signed in to; host checked (`git_cred_host_ok`), never a truncated key; the gh path single-quoted for git's sh (`$`, backticks, `'` inert) | `git/run.cpp`, `gh/run.cpp` |
| `gh api` | path not starting with `-` and without control characters, host by GitHub's rules, method a plain word; owner / name / sha validated and branches percent-encoded by the callers | `gh/run.cpp`, `gh/*.cpp` |
| Executables | resolved on PATH ourselves (absolute dirs only, never the current or a repository directory); only `.exe` / `.com`, also for absolute paths: a `.bat` / `.cmd` runs through cmd.exe, which re-parses the command line (`&` in a file name would run a command) | `core/proc.cpp` |
| Editor / terminal templates | split into arguments with Windows rules, `{path}` substituted inside one argument; paths are absolute (never look like options) | `app/external.cpp` |
| Opening repository files | every path handed to Explorer / an editor / the shell must be absolute and plain (`path_abs_safe`: no `..`, `.`, alternate data streams, device names, `\\?\` / `\\.\`, trailing dots / spaces) - history paths come from commits and are joined to the repository root; "open with default program" (and the editor fallback when none is configured) refuses types that would run (`path_opens_as_program`: AssocIsDangerous + a fixed list of programs, scripts, shortcuts, installers, macro documents, no extension); folders open with the `explore` verb | `core/pathsafe.cpp`, `app/external.cpp` |
| URLs to the browser | `http` / `https` with a host, printable ASCII without spaces, quotes, angle brackets, backslash, caret, backtick, braces or pipe (`url_web_safe`): no `file:`, `javascript:`, custom protocols, nor characters a browser command line could split on | `core/pathsafe.cpp`, `app/external.cpp` |
| Deleting / recycling working files | the relative path must pass `path_rel_safe` (no `..`, drives, streams, device names, `.git` / `git~1`), the joined path must fit (never cut), and no folder between the repository root and the entry may be a junction / symlink (`git_worktree_path_w`); the entry itself may be a link: it is removed, not followed; read-only bits are only cleared on plain files | `git/index.cpp`, `app/changes_logic.cpp` |
| `.gitignore` append | opened with `FILE_FLAG_OPEN_REPARSE_POINT` and refused when it is a link or a folder (a checked-out symlink would otherwise be written through) | `git/index.cpp` |
| Clone destination | only a destination that didn't exist ("not found", not "access denied") is removed after a failed / cancelled clone, an existing empty folder is only emptied; a link found there is removed, never descended into; links inside are removed, not followed | `git/remote.cpp` |
| Parsers | bounds-checked, flat tables with u32 offsets; JSON depth 64; hunk counts / numbers saturate or fail; fuzz-style test with random bytes + format fragments through every parser | `git/*.cpp`, `gh/*.cpp`, `core/json.cpp` |
| Output size | one-file diffs stop git at `max_bytes`; stdout that can't be stored (out of memory / 4 GiB) fails the call instead of looking complete; stderr is kept to 8 MiB (head + `[...]` + latest tail), so a remote streaming progress forever can't grow memory without bound | `core/proc.cpp` |
| Hostile text in the UI | ImGui calls use `"%s"` (clang checks `IM_FMTARGS`); `err_set`, `buf_printf`, `cli_fail` and the patch writer are format-checked too (`PRINTF_FMT`); progress lines drop control characters / ANSI escapes; ImGui does no bidi, so U+202E can't reorder a name | `core/types.h` |
| Settings ini | values are written one per line with control characters replaced, so a pasted alias / command can't inject `Editor=` or `GitPath=` lines | `app/settings.cpp` |

## SSH passphrases and host keys (askpass)

Not implemented; `GIT_ASKPASS` / `SSH_ASKPASS` stay cleared and ssh prompts fail with ssh's message (decision log,
DESIGN.md §10). Reasons: GitHub over HTTPS needs no prompt (gh is the credential helper); SSH users have ssh-agent /
Pageant / the Windows OpenSSH agent; an askpass dialog would show text the remote side partly controls
(keyboard-interactive prompts come from the server) inside the app's own trusted-looking UI, and background auto
fetches would pop prompts at random times. First contact with a new SSH host (host key) and encrypted keys
without an agent: run `ssh -T git@<host>` / `ssh-add` once in a terminal.

## Known limitations

- A repository's own `.git/config` (`core.fsmonitor`, `core.sshCommand`, hooks, filters, `credential.helper`) runs
  as git runs it. Unlike a terminal, the app runs `git status` as soon as a repository is opened and fetches it in
  the background (auto fetch, and right away when it wasn't fetched for a while): open only folders you trust as
  much as you would `cd` into them with a git-aware prompt. `safe.bareRepository` is not forced (an embedded bare
  repository is only used when its own folder is added).
- Reads without an output cap besides the 4 GiB table limit: `git log` pages, `cat-file blob`, `git diff` of a whole
  commit (`git_diff_revs_all`), `--paginate` API calls. A hostile repository with a gigantic commit message or file
  can make the app use a lot of memory (it fails cleanly at the limit). Perf workstream: caps / streaming.
- Check details URLs come from the CI apps installed on the repository (third parties): they open in the browser
  if they are plain http(s) URLs, like clicking a link on github.com; the tooltip doesn't show the target host.
- Junction / symlink checks are made right before the operation; a local process swapping a folder for a link in
  that instant (TOCTOU) is out of scope.
- ImGui labels built from file / branch names that contain `##` / `###` change the widget ID (cosmetic: a label is
  cut or two items share state; no security effect).
- Inherited `GH_HOST`, `GH_TOKEN`, `GH_REPO`, `GIT_SSH_COMMAND`, `GIT_CONFIG_PARAMETERS`, `GIT_SSL_NO_VERIFY` and the
  user's git config are honoured: they are the user's choice, not the repository's.
- The portable ini next to the exe is trusted: whoever can write it chooses the git / gh / editor programs.
- The file-symlink case of the `.gitignore` test needs Developer Mode (unprivileged symlinks); without it only the
  junction case runs.
