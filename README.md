<img src="assets/icon-256.png" alt="" width="64" align="right">

# Sandcat

A lightweight native git / GitHub client for Windows, with GitHub Desktop's everyday workflow. It covers repositories,
changes with per-line commits, history, branches, sync, conflicts, stash, forks and CI status, all in one small exe
built on Dear ImGui. It starts instantly and uses no CPU when idle. Every operation runs your installed
[Git for Windows](https://git-scm.com/download/win) and [GitHub CLI](https://cli.github.com), so hooks, LFS,
credential helpers, signing and your git config behave exactly as they do in your terminal.

![Changes: per-file and per-line selection, the commit box and a diff with changed-word emphasis](docs/img/changes.png)

## Features

- **Repositories**: add, create, or clone (your GitHub repositories, GitHub Enterprise or any URL), grouped by owner.
- **Changes**: commit whole files, hunks or single lines. Unified or split diffs with changed-word emphasis, image
  diffs, and discard / ignore / stash.
- **Commit**: summary and description, co-authors, amend, undo last commit.
- **History**: filter, compare, revert, cherry-pick, reset, tag, and create branches from any commit.
- **Branches, remotes, tags and stashes** are always visible in the navigation pane, with merge, squash, rebase and
  "bring my changes along" switching.
- **Sync**: fetch, pull, push / publish, force push with lease, auto fetch, and guidance when a branch has diverged.
- **Conflicts**: merge, rebase, cherry-pick, revert and stash conflicts. Take either side, edit, continue or abort.
- **GitHub**: publish, forks with an `upstream` remote, CI check status, and pull requests.
- Keyboard shortcuts for everything (`F1` lists them), plus system / dark / light themes and zoom.

Status: in development, see [docs/PLAN.md](docs/PLAN.md). Design: [docs/DESIGN.md](docs/DESIGN.md).

## Requirements

Windows 10 or 11, x64.

| Dependency | Required? | Used for |
|---|---|---|
| [Git for Windows](https://git-scm.com/download/win) 2.35 or newer, on `PATH` | Required | Every git operation |
| [GitHub CLI](https://cli.github.com) (`gh`), on `PATH`, signed in with `gh auth login` | Optional | Sign-in, cloning your repositories, publishing, forks, CI checks and pull requests. Plain git works without it. |
| A code editor, e.g. [Visual Studio Code](https://code.visualstudio.com) | Optional | "Open in editor" (any command can be set in Options) |

## Download

Get `sandcat.exe` from [Releases](https://github.com/0xrsp/sandcat-vcs-gui/releases). There is no installer.
Settings are saved in `%APPDATA%\lw-gh-gui\lw-gh-gui.ini`. If a `lw-gh-gui.ini` file sits next to the exe, Sandcat
uses that one instead (portable mode).

## Build

You need [simpbuild](https://github.com/0xrsp/simpbuildcpp/releases) (`simpbuild` on `PATH`),
[LLVM](https://github.com/llvm/llvm-project/releases) (`clang-cl`, `lld-link`, `llvm-rc` on `PATH`), Visual Studio or
its Build Tools (only for the MSVC headers and libraries) and the Windows SDK. No developer prompt (`vcvars`) is
needed. All other dependencies are in `third_party/`: vendored, plus the
[libzcomms](https://github.com/0xrsp/libzcomms), [libextupdate](https://github.com/0xrsp/libextupdate) and
[libcodeedit](https://github.com/0xrsp/libcodeedit) git submodules.

```
git clone --recursive https://github.com/0xrsp/sandcat-vcs-gui    # or, in a clone: git submodule update --init
simpbuild build -c release
build\sb-release\lw-gh-tests.exe
```

`build\sb-release\` then holds `build\sb-release\sandcat.exe` (the app), `build\sb-release\lw-gh-cli.exe` (a dev / test
CLI) and `build\sb-release\lw-gh-tests.exe`. Run `simpbuild build` for a debug build (`build\sb-debug\`).

## Privacy and security

- No telemetry and no accounts of its own. The only network access is what git and gh do for you.
- Your GitHub token never passes through the app. gh keeps it, and git asks gh for credentials.
- Sandcat treats repository contents (file names, refs, URLs, gh output) as untrusted. See
  [docs/SECURITY.md](docs/SECURITY.md).

## License

MIT, see [LICENSE](LICENSE). Code in `third_party/` keeps its own license (Dear ImGui MIT, Inter OFL 1.1, libzcomms, libextupdate and libcodeedit their own).
