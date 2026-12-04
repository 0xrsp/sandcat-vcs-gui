# lw-gh-gui

<img src="assets/icon-256.png" alt="" width="64" align="right">

A lightweight native Windows git / GitHub client with GitHub Desktop's everyday workflow — repositories, changes with
per-line commits, history, branches, sync, conflicts, stash, forks and CI status — in one small exe built on
Dear ImGui. It starts instantly, idles at 0 % CPU, and drives the installed
[Git for Windows](https://git-scm.com/download/win) and [GitHub CLI](https://cli.github.com) (`gh auth login` is the
sign-in), so hooks, LFS, credential helpers, signing and your git config behave exactly as in your terminal.

Status: in development, see [docs/PLAN.md](docs/PLAN.md). Design: [docs/DESIGN.md](docs/DESIGN.md).

![Changes: per-file and per-line selection, the commit box and a diff with changed-word emphasis](docs/img/changes.png)

## Features

- **Repositories**: add, create (`git init` with an optional README and .gitignore template), clone (your GitHub repositories, GitHub
  Enterprise hosts gh is signed in to, or any URL), remove, aliases, grouped by owner; Explorer / terminal / editor.
- **Changes**: every changed file with a checkbox; select single lines or hunks of a diff for a partial commit;
  unified or split diff, hide whitespace, changed-word emphasis; discard files, hunks or lines (new files go to the
  Recycle Bin — files it can't take are only deleted after you confirm); ignore files; stash all / restore.
- **Commit**: summary + description with the 50 / 72 counter, co-authors, amend (also from History), undo last
  commit, identity prompt when git doesn't know your name yet.
- **Image diffs**: PNG, JPEG, GIF, BMP, ICO, TIFF and WebP shown old / new side by side, as a swipe or an onion skin,
  with sizes — in Changes, History and stashes.
- **History**: infinite list, filter by message or author, commit details and diffs; revert, cherry-pick,
  create branch / tag, reset, check out, amend; compare to a branch with merge / squash / rebase.
- **Navigation pane**: repositories, branches, remotes with their branches, tags and stashes always visible, with a
  filter (Ctrl+T / Ctrl+B), counts, context menus and a "+" per section; new, rename, delete (also on the remote),
  switch with "leave my changes here" or "bring them along", check out remote branches, merge, squash and merge,
  rebase, compare, update from default; push / check out / delete tags; show / apply / pop / drop any stash.
- **Toolbar + status bar**: Fetch, Pull ↓N, Push ↑N / Publish, New branch, Merge, Rebase, Stash, Pop, Terminal,
  Explorer, Editor and Pull request in one row, CI checks and the gh account at its end; progress and cancel, force
  push with lease, auto fetch, diverged-branch and rejected-push guidance. The status bar shows path, branch ->
  upstream, ahead / behind, operation in progress, last fetch, the running task and the git / gh state.
- **Conflicts**: merge, rebase, cherry-pick, revert, `git am` and stash conflicts listed with the branch names; take
  either version, open in your editor, continue / skip / abort.
- **GitHub**: publish to your account or an organization (github.com or Enterprise), forks with an `upstream`
  remote, CI check status of the pushed commit, create / open pull requests in the browser.
- **App**: light / dark / follow Windows plus named themes (Solarized, Dracula, Nord, ...), zoom, keyboard shortcuts
  for everything (F1 lists them).

<p>
<img src="docs/img/history-image-diff.png" alt="History with an image diff" width="49%">
<img src="docs/img/conflicts.png" alt="Resolving merge conflicts" width="49%">
</p>

![The navigation pane with a branch's context menu](docs/img/branches.png)

## Requirements

- Windows 10 or 11, x64.
- [Git for Windows](https://git-scm.com/download/win) 2.35 or newer on `PATH`.
- [GitHub CLI](https://cli.github.com) on `PATH` for the GitHub features, signed in with `gh auth login` (the app
  offers to run it for you). Everything else works without it.

## Build

Needs LLVM (`clang-cl`, `lld-link`, `llvm-rc` on `PATH`), CMake ≥ 3.29, Ninja, Visual Studio (only for the MSVC
headers / libraries) and the Windows SDK. No `vcvars`.

```
cmake --preset release
cmake --build --preset release -- -j 6
build\release\lw-gh-tests.exe
```

`build/release/` then holds `lw-gh-gui.exe` (the app), `lw-gh-cli.exe` (dev / test CLI: `lw-gh-cli help`) and
`lw-gh-tests.exe`. The icon (`assets/icon.ico`) is generated from `assets/icon.svg` by `tools/make_icon.ps1`.

## Usage

Start `lw-gh-gui.exe`, then clone, create or add a repository (or drop a folder on the window). Changes shows what
you changed: tick files or click lines in the diff gutter, write a summary, Ctrl+Enter commits. The toolbar row has
fetch / pull / push (or publish); the navigation pane on the left switches repositories and branches (double-click or
Enter in its filter) and has a context menu on everything. Settings are kept in `lw-gh-gui.ini` in your
roaming app data folder (or next to the exe when a `lw-gh-gui.ini` is already there: portable).

| Shortcut | Action | Shortcut | Action |
|---|---|---|---|
| Ctrl+Enter | Commit | Ctrl+1 / Ctrl+2 | Changes / History |
| Ctrl+T | Filter repositories | Ctrl+B | Filter branches (Enter switches) |
| Ctrl+Shift+N | New branch | Ctrl+Shift+M | Merge into current branch |
| Ctrl+P | Push | Ctrl+Shift+P | Pull |
| Ctrl+Shift+T | Fetch | F5 | Refresh (also CI checks) |
| Ctrl+G | Go to the summary | Ctrl+F | Filter the current list |
| Ctrl+Shift+S | Stash all changes | Ctrl+H | Show stashed changes |
| Ctrl+R | Create / open pull request | Ctrl+Shift+G | View on GitHub |
| Ctrl+Shift+O | Clone repository | Ctrl+O | Add local repository |
| Ctrl+= / Ctrl+- / Ctrl+0 | Zoom | F1 | All shortcuts |

## Privacy and security

- No telemetry, no accounts of its own, no network access except what git and gh do for you (fetch / pull / push /
  clone, and GitHub API calls through `gh` for your repositories, publishing, forks, checks and pull requests).
- Your GitHub token never passes through the app: gh keeps it, and git asks gh for credentials per call (for GitHub
  hosts gh is signed in to). Other remotes use your own git credential setup.
- Repositories are treated as untrusted input (file names, refs, URLs, gh output); see
  [docs/SECURITY.md](docs/SECURITY.md) for the threat model and what is defended where.

## License

MIT, see [LICENSE](LICENSE). Third-party code in `third_party/` keeps its own licenses (Dear ImGui MIT, Inter OFL 1.1).
