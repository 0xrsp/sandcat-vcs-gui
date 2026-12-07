# lw-gh-gui - Design & Knowledge Base

## 1. Goal

A small, fast, native Windows alternative to GitHub Desktop: the same everyday workflow (repositories list, changes
with partial commits, history, branches, sync with GitHub, conflicts, stash, forks, CI status) in one ~2 MB exe
that starts instantly and idles at 0% CPU. Not a git library: it drives the installed **git** and **GitHub CLI**.

Non-goals (v1): bundling git, own HTTP / OAuth code (one exception: the signed-in account's public avatar, §10),
in-app pull request review, issues, interactive rebase (reorder / squash by drag), avatars in history / lists,
multiple windows, macOS / Linux.

## 2. Reference projects

- `K:\source\peregrine-decomp` - library policy, code style, GUI framework (ImGui + Win32 + D3D11, theme, settings
  ini through ImGui's handler), toolchain conventions (clang-cl + lld, glob per area, self-registering
  tests / commands), CLAUDE.md rules. `core/{types,arena,vec,json,hashmap,strpool,file,timer,sort}` and
  `app/theme.*` were copied from it (MIT, same author); `app/main_gui.cpp`, `app/settings.*`, the test harness and
  the CLI registry are trimmed versions of its files.
- GitHub Desktop (behaviour reference only, no code): what each operation does in git terms (dugite + `git` CLI),
  the layout, the partial-commit model, branch-switch-with-changes, fork behaviour, the sync button states.

## 3. Toolchain (same as peregrine-decomp, measured 2026-12-04)

| Tool | Version |
|---|---|
| clang-cl / lld-link / llvm-rc | 23.1.5 (standalone LLVM on PATH) |
| simpbuild | native build driver (`simpbuild.sb`, requiring `libzcomms`, `libextupdate` and `libcodeedit` from `third_party/`) |
| MSVC STL + CRT, Windows SDK | VS 2026 (14.52), SDK 10.0.26100 - found by clang-cl, no vcvars |
| git (run time) | Git for Windows 2.56.1 (`C:\Program Files\Git\cmd\git.exe`); minimum 2.35 |
| gh (run time) | 2.103.3 (`C:\Program Files\GitHub CLI\gh.exe`) |

Flags: `/EHs-c- /GR- -D_HAS_EXCEPTIONS=0`, `/W4` warning-free, `/utf-8`, C++20, static CRT, x86-64-v2 baseline.
Targets: `imgui` (static), `lw_core` (static: `src/core`, `src/git`, `src/gh`), `lw_cli_cmds` (static, linked
`/WHOLEARCHIVE`), `sandcat.exe` (`lw-gh-gui`, WIN32), `lw-gh-cli.exe` (console), `lw-gh-tests.exe`.

## 4. Dependencies

| Dependency | Kind | Why |
|---|---|---|
| Dear ImGui 1.93.1-docking (MIT) | vendored | GUI |
| Inter 4.1 (OFL) | vendored, embedded RCDATA | UI font (Cascadia Mono / Consolas from the system for diffs) |
| libzcomms | git submodule `third_party/libzcomms` | shared C-style code of our Win32 / ImGui apps: core containers, JSON, process runner, shell open, path checks, app folders, D3D11 / window / font / colour helpers (decision §10) |
| libextupdate | git submodule `third_party/libextupdate` | self-update from GitHub releases (`0xrsp/sandcat-vcs-gui`, GUI only; reuses libzcomms) |
| libcodeedit | git submodule `third_party/libcodeedit` | syntax highlighting of diff lines (`ce_core` only, GUI only; reuses libzcomms), shared with Overseer and Peregrine |
| Windows SDK | system | Win32, D3D11, DXGI, DWM, WIC (screenshots, later image diffs), shell (Recycle Bin, folder picker) |
| git.exe | external, run time | every git operation (decision §10) |
| gh.exe | external, run time | GitHub login + every GitHub API call (decision §10) |

Written ourselves on purpose: porcelain / log / diff parsers, patch builder for partial staging, progress parsing,
the GitHub remote URL parser. The process runner, JSON and the other primitives started here and now live in
libzcomms (shared with peregrine-decomp, multi-acc-ade, sane-win-term).

## 5. Code style

See CLAUDE.md (identical rules to peregrine-decomp). Specific here:

- **Flat results.** Every parser produces a struct of `Vec<Rec>` tables plus one `Vec<char>` text buffer; records
  hold `u32` offsets into the text (offset 0 = ""). One `*_free` releases a whole result. The UI keeps whole results
  (snapshots) and swaps them between frames; it never patches them in place.
- **One file per area** under `src/git/` and `src/gh/` with its own header; the CLI command for an area lives in
  `src/cli/cmd_<area>.cpp`; tests in `tests/test_<area>.cpp`. Areas never edit each other's files.
- **Arguments, not command lines.** git / gh arguments are arrays; paths go after `--`; path lists go through
  stdin (`--pathspec-from-file=- --pathspec-file-nul`) so huge selections never hit the 32 K command line limit.
- **Machine formats only.** Parse `-z` NUL-separated output, porcelain v2, `--format` with `%x00` / `%x1e`
  separators, `--json` from gh. Never parse human output when a machine format exists; when we must (progress
  lines, some error messages), git runs with `LC_ALL=C`.

## 6. Architecture

```
src/core   proc (child processes), vec, arena, json, hashmap, strpool, file, text (string tables), timer, sort
src/git    run (git_run), repo, status, log, refs, config, diff, patch, index, commit, branch, merge, stash,
           tag, remote (+ progress)
src/gh     run (gh_run), auth, user, repos, remote_url, checks, pulls
src/cli    lw-gh-cli: registry + one cmd_<area>.cpp per area
src/app    lw-gh-gui: main_gui (shell), theme, settings, ui (frame), layout, tasks, repo session, widgets,
           hotkeys, views (changes, history, toolbar, dialogs)
tests      lw-gh-tests: harness + test_<area>.cpp, temp repos with isolated git config
```

### 6.1 Processes (`zc/proc.h`, libzcomms)

`proc_run` = CreateProcessW with `CREATE_NO_WINDOW | CREATE_SUSPENDED`, assigned to a job object
(`KILL_ON_JOB_CLOSE | BREAKAWAY_OK`), then resumed. stdout / stderr each drained by a reader thread, stdin fed by a
writer thread, `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` so concurrent children never inherit each other's pipes. The caller
thread polls the process handle every 20 ms for cancel / timeout; cancel and timeout terminate the job (whole tree:
ssh, credential helpers, hooks). After the child exits the readers get 3 s for grandchildren holding the pipes, then
the job is terminated. Executables are resolved on PATH ourselves (absolute dirs only, `.exe` / `.com` only): never
the current directory, never a repository's directory, never `.bat` / `.cmd` (not even by full path). stderr is kept
to 8 MiB (head + `[...]` + latest tail); stdout that can't be stored fails the call (`out_limited`). Security
review and threat model: [SECURITY.md](SECURITY.md).

### 6.2 git layer (`src/git`)

`git_run` adds fixed options and environment to every call:

- `-c core.quotepath=false -c color.ui=false -c core.editor=: -c advice.detachedHead=false`
- `GIT_TERMINAL_PROMPT=0 GIT_OPTIONAL_LOCKS=0 GIT_PAGER=cat GIT_EDITOR=: GIT_SEQUENCE_EDITOR=: LC_ALL=C LANGUAGE=C`,
  `GIT_ASKPASS` / `SSH_ASKPASS` cleared (no console to prompt on: auth failures come back as errors), and inherited
  variables that would redirect the call cleared (`GIT_DIR`, `GIT_WORK_TREE`, `GIT_INDEX_FILE`,
  `GIT_OBJECT_DIRECTORY`, `GIT_*_PATHSPECS`, `GIT_EXTERNAL_DIFF`, ...: SECURITY.md).
- Optional per-call credential override for one host (§6.3): `-c credential.https://<host>.helper=` (resets the
  list for that host) then `-c credential.https://<host>.helper=!'<gh>' auth git-credential` (host checked, gh's
  path single-quoted for git's sh).

Read side (fast, run often, never take locks): `status --porcelain=v2 --branch -z --untracked-files=all`
(+ `--ignore-submodules=dirty`, + `--ignored=matching` in the snapshot), `log -z --format=<fields %x1e-separated>`,
`for-each-ref --format`, `rev-list --left-right --count`, `diff --no-ext-diff --no-color -z`, repo state from files in
the git dir (`MERGE_HEAD`, `rebase-merge/`, `rebase-apply/`, `CHERRY_PICK_HEAD`, `REVERT_HEAD`). Output of a hostile
repository is bounded (`max_stdout`): log pages and searches 128 MiB (complete commits kept, `GitLog.truncated`),
one-file diffs the caller's max (else 256 MiB) -> `too_large`, `git_diff_revs_all` 256 MiB (`DiffSet.truncated`),
blobs the caller's max (else 1 GiB); `gh api` 16 MiB per call, 128 MiB paginated.

Write side: everything else (index, commit, branch, merge, rebase, cherry-pick, revert, reset, stash, tag, remote
ops). One write at a time per repository (the GUI task queue serializes them); git's own `index.lock` is the backstop
and its error is shown verbatim.

Linked worktrees (`git/worktree.h`, prefix `git_wt_` / `GitWt`: the older `git_worktree_*` functions mean "the files of
the working tree"): `git worktree list --porcelain` with `-z` from git 2.36 on (line mode for 2.35, whose output is
C-unquoted when a value is in double quotes), add (existing local branch, checked first with `rev-parse --verify
refs/heads/<b>` so git never detaches at a tag or guesses a remote branch / `-b` new branch / `--detach`), remove,
prune, lock, unlock, move; every path after `--`. A branch checked out in another worktree fails `worktree add`,
`switch` and `branch -d/-D` with `GF_IN_WORKTREE` (git 2.56: "'x' is already used by worktree at '<path>'", "cannot
delete branch 'x' used by worktree at '<path>'"; older: "is already checked out at"); `worktree remove` with changes
is `GF_LOCAL_CHANGES`. Paths are compared with `git_wt_path_same` (case-insensitive, either separator, 8.3 names
expanded: `%TEMP%` can be `C:\Users\ZZ_8MU~1\...` while git prints long paths).

### 6.3 GitHub (`src/gh`) and authentication

- The GitHub CLI owns the login. `gh auth status` decides signed in / not; "Sign in" opens a visible console running
  `gh auth login --web --git-protocol https --hostname <host>` (interactive tools need a real console), and the
  app re-checks when it exits. We never read, store or log a token.
- API: `gh api <path> [--paginate] [--method X] [-f k=v]` and a few `gh repo` subcommands, JSON parsed with
  `zc/json.h`. ~100-300 ms per call is fine for these uses; a later speedup could be `gh auth token` + WinHTTP.
- git network commands against a GitHub host (remote URL host is github.com or a host `gh auth status` knows) get
  gh as their credential helper for that call only (§6.2), so push / pull / fetch / clone use the same account as the
  API without `gh auth setup-git` and without touching the user's git config. Other hosts and SSH remotes use the
  user's own setup (agent / keys / GCM); prompts are impossible (no console) and fail with git's message.
- Remote URL parsing: `https://host/owner/name(.git)`, `git@host:owner/name(.git)`, `ssh://git@host[:port]/owner/name`.
- Forks: `repos/{o}/{r}` gives `fork` + `parent`. On clone of a fork (or first open), an `upstream` remote pointing
  at the parent is added, and the user chooses "contribute to the parent" (PR base / default-branch comparisons use
  upstream) or "for my own purposes" (origin), saved in the repo's git config as `lwgh.forkBehavior`.
- CI status: `repos/{o}/{r}/commits/{sha}/check-runs` + `.../status` (legacy statuses) merged into one list with
  an aggregate (pending / success / failure / neutral), polled while visible and pending.
- Pull requests: only "Create pull request" (browser, compare URL `/{base_owner}/{repo}/compare/{base}...{head_owner}:{branch}?expand=1`)
  and "View pull request" when `repos/{o}/{r}/pulls?head=owner:branch` finds one.

### 6.4 Diffs and partial commits

`git/diff.h` fixes the `DiffFile` shape (hunks + lines + text). Which diff a view shows:

| View | Command |
|---|---|
| Changes, tracked file | `git diff --no-ext-diff --patch --no-color [-w] HEAD -- <path>` (no HEAD yet: against the empty tree) |
| Changes, untracked file | `git diff --no-index --no-ext-diff --patch -- NUL <path>` (exit code 1 = differences, not an error) |
| Changes, renamed (staged rename) | `-M` with both paths |
| History, commit file | `git diff --no-ext-diff --patch <sha>^! -- <path>` (root commit: `git show --format= <sha> -- <path>`; merges: first parent) |
| Stash / compare | `git diff <a> <b> -- <path>` |

Files over a size / line limit come back `too_large` (the view offers "show anyway"); binary files `binary`.
Binary image files (png, jpg / jpeg / jfif, gif, bmp, ico, tif / tiff; each only through the built-in decoder its
extension names, SECURITY.md) are shown by `app/image_view.*` instead
of the placeholder when the caller passes `DiffViewOpts.image` (where the two versions come from: Changes = `HEAD` vs
the working file, History = `<sha>^1` vs `<sha>`, stash = `<stash>^1` vs the stash / its untracked commit): bytes
from `git_blob_bytes` / `git_worktree_bytes` (50 MB cap) on a read task, WIC decode to RGBA there (icons: the largest
frame; over 4096 px scaled down; over 16384 px refused), D3D11 textures created on the UI thread, one pair cached.

Partial commits (GitHub Desktop's model): every changed file in the Changes list has a selection - all, none, or a
set of selected `+` / `-` lines. Commit = rebuild the index for exactly that selection, then `git commit`:

1. `git reset -q -- <all listed paths>` (unborn HEAD: `git rm --cached -r -q --ignore-unmatch`) - the index is ours.
2. Fully selected files: `git add -A --pathspec-from-file=- --pathspec-file-nul` (handles deletions + renames).
3. Partially selected files: build a patch (`git/patch.h`) - selected `+` lines kept, unselected `+` lines dropped,
   selected `-` lines kept, unselected `-` lines turned into context; hunk headers recounted; new files get
   `new file mode` + `--- /dev/null` - and `git apply --cached --recount --whitespace=nowarn -` it.
4. `git commit -F - --cleanup=whitespace` with the message on stdin.

Discarding selected lines is the inverse: a patch of only the selected lines applied with `git apply -R` to the
working tree. Whole-file discards of untracked files go to the Recycle Bin, never a hard delete (on drives without a
Recycle Bin - network / removable - the confirmation says so and asks for "Delete permanently" explicitly).

Selections across refreshes (`app/changes_logic.*`): the store keeps per path the include state (all / none /
partial), and for partial files the diff the line bits refer to plus its content hash. A refresh re-diffs the shown
file and every partial one; an equal hash keeps the selection as is, a changed diff carries it over line by line
(removed lines by old line number + text, added lines by text + n-th occurrence; new lines follow the majority of the
old selection). The commit task re-diffs every partial file on the worker and refuses when a hash differs, so line
indices from an older diff can never stage the wrong lines; after a commit what is left starts fully included.
With "hide whitespace" the shown diff is a separate read-only `-w` diff (no line selection / discard).

### 6.5 GUI architecture

Same shell as peregrine-decomp: one Win32 window, D3D11, ImGui; the loop sleeps in `MsgWaitForMultipleObjectsEx`
unless there is input (1 s grace) or background work (10 fps for progress). No docking: a fixed three-pane layout
(§6.6).

- **Tasks** (`app/tasks.*`): background work = a function run on a worker thread with a progress line + fraction,
  a cancel flag, and a result (ok + message) delivered to a completion callback on the UI thread in `ui_poll`.
  Workers wake the UI with `PostMessage(hwnd, WM_NULL)`. Per repository, write tasks run one at a time in order;
  read refreshes run concurrently with nothing that writes.
- **Repository session** (`app/repo.*`): for the selected repository a `RepoSnap` - status, branches, repo state,
  stash list, remotes, HEAD info, ahead / behind, GitHub info (separate, slower) - built on a worker and adopted
  between frames (the UI never sees a half-built snapshot). Refresh triggers: after every write task, on window
  activation and F5 (everything), on file-system changes (ReadDirectoryChangesW, debounced 300 ms; only the parts the
  changed paths can affect), and every `auto_fetch_minutes` a background fetch.
  Implementation (`app/repo.*`, pure parts in `app/repo_logic.*` with tests): `RepoSnap` = status (also branch, oid,
  upstream, ahead / behind), repo state (from the git dir's files), branches, tags, stashes (+ our stash for the
  current branch), remotes, unpushed shas, default branch, identity, linked worktrees, FETCH_HEAD time (per worktree:
  read from the git dir, not the shared one), ignored paths; `GitRepoInfo` is
  read once when the repository opens and reused. One refresh in flight plus one pending (coalesced, the pending
  one's parts OR-ed); a repository switch bumps a session id so late results are dropped. Write tasks refresh their
  repository through a task observer (no wrapper code in the views). Missing folders / non-repositories show Locate /
  Try again / Remove.
  **Snapshot parts** (§12): `repo_snap_build` runs the requested parts (`RepoPart`: status, branches + recent,
  unpushed, tags, stash, remotes, identity, worktrees) as independent read-only git calls on up to 4 threads (one process each,
  longest first); the parts not requested are deep-copied from the current snapshot on the UI thread before the task
  starts (the worker never reads `s_snap`). The state files and FETCH_HEAD's time are read every time. Branches come
  from `for-each-ref` without `%(upstream:track)` / `%(upstream:short)` (both cost per branch): the HEAD branch's
  ahead / behind are taken from status, "gone" = the upstream ref isn't in the list, the short upstream name is
  stripped by the parser; recent branches reuse the listed names (one process less).
  **Watcher**: ReadDirectoryChangesW (overlapped, recursive) on the working tree root; `repo_watch_parts` maps each
  changed path to parts (working files / index / info/exclude -> status; HEAD -> status, branches, unpushed, recent;
  refs/heads, refs/remotes -> status, branches, unpushed; refs/tags -> tags; refs/stash + its reflog -> stash;
  packed-refs -> all ref parts; config -> remotes, identity, branches, status, unpushed; MERGE_HEAD & co / rebase /
  sequencer -> state files + status; FETCH_HEAD -> state files only; other .git internals, `*.lock`, refs/prefetch,
  notes -> nothing). Working-file events under ignored paths are dropped: status runs with `--ignored=matching`, its
  `!` entries ("out/" for a whole ignored folder, single ignored files) are split out of the status table into a
  lookup set the watcher thread consults under an SRW lock. After 300 ms of quiet the collected parts are posted to the
  UI thread (WM_NULL). `.git/worktrees/<name>` added / removed / locked -> worktrees, its HEAD -> branches + worktrees
  (which branches are checked out elsewhere); the other worktrees' index and logs -> nothing.
  **Linked worktrees**: their git dir (`<main>/.git/worktrees/<name>`: HEAD, index, FETCH_HEAD, MERGE_HEAD & co) and
  the shared one (refs, packed-refs, config, stash) are outside the working tree, so a second watcher runs on the
  shared git dir whenever it isn't inside the working tree (also a separate git dir). `repo_watch_parts_git(rel, own)`
  classifies its events: under `worktrees/<own>/` the per-worktree files count as ours; at the top they are the main
  worktree's (only its HEAD matters: branches + worktrees); shared files as above. Both watchers share one generation
  and parts accumulator.
  GitHub: the app-wide `GhAuthStatus` (refreshed on activation, at most every 30 s) never leaves the UI thread;
  network tasks get credentials as strings via `repo_cred_for_url`. Per repository (cached by path): origin's parsed
  URL and `GhRepoInfo`, fetched once and on `repo_refresh_github` (F5).
- **Views** read only the current snapshot and their own UI state (selection, scroll, per-file line selections
  keyed by path so they survive refreshes); every action is a task.
- **Errors**: a failed task shows git's / gh's message (`git_error_text`) in a dialog with the command that failed;
  nothing is retried silently.
- **Files** (`src/app`): `ui.cpp` (frame: menus, hotkey dispatch, app dialogs, `ui_poll` -> `tasks_poll`),
  `layout.*` (regions, filled through a `ViewTable` of view functions: the real `g_views` or the demo's), `chrome.h`
  (`actionbar.cpp` toolbar row, `statusbar.cpp`), `nav.*` / `nav_sections.cpp` / `nav_logic.*` (navigation pane),
  `icons.*` (icons beyond `ui_icon`),
  `views.h` (every view function + command handler Phase 2 fills, one file per view), `hotkeys.*` (command table with
  handlers + key chords; menus print from it), `tasks.*`, widgets (`widgets.*` small ones, `file_list.*`,
  `diff_view.*`, `image_view.*` (image diffs), `filter_list.*`, `modal.*` incl. the error dialog), `version.h` (About,
  version resource), `options_ui.cpp`, `external.*` (editor / shell /
  Explorer / browser via `proc_spawn`), `demo.*` (`--demo`: sample data through the real widgets).
  Changes tab: `view_changes.cpp` (list + diff + context menus + banners), `commit_box.cpp`, `changes_dialogs.cpp`
  (discard / identity / ignore / undo), `changes_stash.cpp`, `view_conflicts.cpp`, shared through `changes_ui.h`;
  their git work is in `changes_logic.*` / `conflicts_logic.*` (no ImGui, compiled into `lw-gh-tests` in
  `simpbuild.sb`). Scripts drive them through `--script` (§8).
- **Conflicts**: shown instead of the diff while a merge / rebase / cherry-pick / revert is in progress or unmerged
  files exist (stash restore), unless the user picked a non-conflicted file. Sides are named by branch, never
  "ours / theirs": merge = current branch / the merged branch (MERGE_MSG), rebase = the branch rebased onto (branch
  at `onto`) / the branch being rebased (`head_name`), cherry-pick / revert = current branch / the commit, stash
  pop = current branch / the stash. Text conflicts without markers count as resolved and are staged by Continue;
  delete conflicts need a choice. `git am` sessions get the same view (continue / skip this patch / abort). While
  resolving, the commit box and the include checkboxes are hidden (`conflicts_resolving`).
- **Diff view**: rows are precomputed per file (unified: one per line; split: context on both sides, a removed run
  paired with the following added run, empty filler cells); only visible rows are drawn, and only the visible
  columns of each line are expanded (tabs, control characters), so 100k-line files and very long lines cost the same
  as small ones. Changed-word emphasis = the paired lines minus their common prefix / suffix, widened to whole words
  (a change inside an identifier marks the identifier). The line selection is
  the caller's (callbacks), so the view never owns commit state.
- **History** (`view_history.cpp`, `view_compare.cpp`, `history_*.cpp`, `commit_list.*`): the list is pages of a
  fixed tip sha (never `HEAD`, so pages line up while commits arrive): the first `git log --max-count=M <sha>`, the
  next ones `git log --stdin --max-count=M` from the list's frontier (parents of listed commits not listed yet = git's
  walk queue where the last page stopped; a `left..right` range adds `^left`; `a...b` falls back to `--skip`), so a
  deep page costs what the first does. Rows already listed are dropped (clock skew can make the restarted walk repeat
  one). Page sizes grow 300 -> 1000 -> ... -> 10000, the next page requested when the visible rows come within two
  screens of the end; a page cut by the log byte cap (`GitLog.truncated`) doesn't end the list. A hash of HEAD + every branch / tag tip (per snapshot) triggers a reload of as many rows as were loaded; the
  old list stays on screen until the new first page arrives, the selection follows its sha and, when scrolled down,
  the scroll moves by the rows inserted above. Filter = `git_log_search` (debounced 300 ms, one request). Details,
  diffs, compare counts / ranges (`cur..other` / `other..cur` of shas) are read tasks; every context-menu action is a
  write task (`history_logic.cpp`, tested), conflicts end in the repository state. `--view <steps>` drives the views
  for screenshots (`row:N`, `menu`, `dialog:<name>`, `filter:<text>`, `compare:<branch>`, `compare-ahead`, `stash:N`,
  `end`, ...).
- **OS dialogs** (folder / file pickers) can't run inside an ImGui frame: views queue one (`app_pick_folder`),
  `main_gui.cpp` runs it after Present and the callback gets the path on the UI thread.
- **Idle**: nothing animates while idle; `ui_busy` (10 fps) is true only while tasks run, a diff drag-selection
  auto-scrolls or a modal's dimming fades in.

### 6.6 Layout (three panes, workstream L)

A dense power-user layout instead of Desktop's three big dropdown buttons: everything common is one click away,
nothing hides behind a picker popup. Default window 1200 x 750 (100 % pixels, DPI-scaled, at most 90 % of the work
area), minimum 760 x 480 (`WM_GETMINMAXINFO`).

```
+-----------------------------------------------------------------------------------------------------------+
| File  Edit  View  Repository  Branch  Help                                                                |
| Fetch Pull↓2 Push↑1 ▾ | New branch Merge Rebase Stash Pop | Terminal Explorer Editor | Pull request  (o)2/3 @me |
|================================ sync progress strip (2 px) + cancel x after Push while a sync runs ========|
| REPOSITORIES 4      + | Changes (3) | History |  path/of/file.cpp                +9 -5  Unified Split  ... |
| [Filter  Ctrl+T]      |---------------------- |  (banners: slim one-line strips here)                    |
|   v lw-gh-gui  owner  | [x] 3 changed files    |  @@ -10,6 +10,8 @@                                        |
|   peregrine    owner  | [x] M src/a.cpp        |  10 10   context                                          |
|=== (drag: split) =====| [-] M src/b.cpp        |  11    - removed        (gutter click = select line)      |
| BRANCHES & REFS     + | [ ] A docs/c.md        |     11 + added                                            |
| [Filter  Ctrl+B]   x  |                        |                                                           |
| v BRANCHES 5        + |                        |                                                           |
|   v main    ^1   2h   |                        |   (stash shown from the navigation: a strip with          |
| v REMOTES 7         + |                        |    Apply / Pop / Drop / Close + the stash's files / diffs) |
|   v (+) origin        | Summary                |                                                           |
| > TAGS 3              | Description            |                                                           |
| v STASHES 2         + | [Commit 2 files to main]                                                           |
+-----------------------+------------------------+-----------------------------------------------------------+
| [] ...\repo  | main -> origin/main  ^1 | fetched 5m ago  | ==== Fetching: 63%  | git 2.56.1 | gh: me@host |
+-----------------------------------------------------------------------------------------------------------+
```

- **Toolbar row** (`actionbar.cpp`, `theme_toolbar_height`): icon + label buttons in groups - sync (Fetch, Pull with
  ↓N, Push with ↑N; "Publish" without an upstream / remote; a small ▾ (or right-click on Push) offers force push only
  when diverged), branch (New branch, Merge, Rebase, Stash, Pop), open (Terminal, Explorer, Editor), Pull request
  ("PR #N" when one is open). Disabled when not applicable. Right-aligned chips, flat like the status bar's segments
  (no background until hovered, dim text, a 1 px divider between them): CI checks (popover list) and the gh account
  (round GitHub avatar + login, `avatar.cpp`; "Sign in" / "gh missing"). When the window is narrow, groups lose their labels right to left (open, pull
  request, branch, sync; tooltips keep names and keys). A running sync shows a 2 px progress strip along the bottom
  edge and a cancel x after Push. `AbState` (chrome.h) is the whole input, so the demo draws the same row.
- **Navigation pane** (`nav.*`): two panels stacked, split by a draggable line (`nav_split`, the repositories
  panel's share of the column, default 0.3; each keeps its header, filter and two rows), each with a header strip
  (`theme_header_height` on the card color, so it lines up with the middle tabs and the right pane's header), its own
  filter row, keyboard cursor and scrolling. Top: REPOSITORIES (title + count + "+"); below: BRANCHES & REFS ("+" =
  a menu of its sections' add actions) with collapsible sections with counts and a "+" in their header. Without a
  repository only the repositories panel shows. REPOSITORIES (all added ones, grouped by GitHub owner, owner as detail; click opens; menu: open / alias / Explorer /
  terminal / editor / copy path / remove; "+" = clone / create / add), BRANCHES (local; current bold + check, ↑↓ of
  HEAD, "gone" / "local" (unpublished) badges, short age; double-click / Enter = switch with the leave / bring prompt;
  menu: switch, new branch from here, merge / squash / rebase, compare, push / publish (also of a non-current branch),
  rename, delete, copy; "+" = new branch), REMOTES (a collapsible group per remote with its host, remote branches
  below, dimmed when a local branch has them; double-click = switch to the local branch tracking it, else create one
  with `switch -c --track`; group menu: fetch this remote, copy URL, edit remotes), TAGS (menu: check out detached,
  new branch from tag, push to the main remote, delete, copy) and STASHES (click = the stash in the right pane with
  Apply / Pop / Drop; menu: show / apply / pop / drop). The refs filter matches all its sections (a group stays visible
  when a child matches); Ctrl+T focuses the repositories filter, Ctrl+B the refs filter limited to branches (scrolled
  there); Up / Down move within the focused panel, Enter activates the selected match, Esc clears. Rows are virtual (`ImGuiListClipper`, uniform `theme_row_height`),
  context menus re-find their row by key every frame (the list can change under an open menu). Section collapse is
  saved (`nav_collapsed` bits); remote groups collapse per session. The sections are callbacks (`NavSectionDesc`), so
  the demo fills them with sample data.
- **Middle pane**: compact "Changes (N) | History" tabs as tall as the other panes' header strips
  (`theme_header_height`: repositories panel header, diff / commit header), then the Changes list + commit box or the History
  / compare list (D's views, hosted unchanged).
- **Right pane**: banners (in-progress operations, stashed changes, undo, identity, gh not signed in, git / gh
  missing) as slim strips on top, then the diff / commit details / conflicts / compare / the navigation's stash. A
  click in the middle pane or a tab change returns from the stash to the tab's content.
- **Status bar** (`statusbar.cpp`, `theme_statusbar_height`): repository path (cut from the left; click = Explorer),
  branch -> upstream (click = Ctrl+B), ↑N ↓M, operation in progress ("REBASING 2/5", "3 CONFLICTED"), last fetch,
  the running task (the first write task, else the first read) with a mini progress bar and "+N" more, git version
  (red when missing), gh account (amber when missing / not signed in; click signs in).
- **Empty states** are compact (`layout_empty`: icon + title, a hint, small buttons): no repository (clone / create /
  add; the navigation still shows REPOSITORIES with its "+"), repository missing (Locate / Try again / Remove).
- Widths: navigation `nav_width` (default 210) and middle `sidebar_width` (default 320), both saved at 100 % scale and
  scaled by DPI * zoom; a narrow window shrinks the middle, then the navigation pane (content keeps >= 300). Zoom
  (Ctrl+= / Ctrl+- / Ctrl+0) scales fonts and every size given in 100 %-pixels (`ui_px` / D's `theme_*` metrics).

### 6.7 Toolbar, repositories, branches, sync, GitHub (workstream H)

Files: `toolbar.cpp` (sync engine, sync dialogs; the pickers are gone, §6.6), `actionbar.cpp` (toolbar row),
`nav_sections.cpp` (repository / branch / remote / tag / stash sections), `dialogs_repo.cpp` (welcome / missing views,
add, create, remove, alias, dropped folders), `dialog_clone.cpp`, `dialog_publish.cpp`, `dialog_repo_settings.cpp`,
`dialogs_branch.cpp`, `github_ui.cpp` (checks + account chips, pull request, banners, sign-in, fork prompt);
`toolbar_ui.h` is their shared header. Everything that runs git / gh is in `toolbar_logic.*` / `github_logic.*` /
`nav_logic.*` (no ImGui, compiled into `lw-gh-tests` in `simpbuild.sb`); requests
copy every string (paths, refs, the credential helper from `repo_cred_for_url`) so workers never point into a
snapshot.

- **Repositories** (navigation pane): rows grouped by origin's owner when origin is on github.com or a gh host,
  "Other" last (`tb_repo_order`). Origins of all listed repositories are read once on a read task (`git config
  --local remote.origin.url`), again after add / clone / remove; the selected repository uses its live snapshot. "+"
  (clone / create / add), right-click: alias, Explorer / terminal / editor, copy path, remove (confirmed; never
  deletes files). Add checks the folder on a task (`git_repo_check`): a subfolder adds its toplevel, a non-repository
  offers "create a repository here". Dropped folders go the same way.
- **Branches** (navigation pane): local branches, remote branches under their remote (checking one out switches to
  the local branch tracking it / named like it, else runs `switch -c --track`, `nav_local_for_remote`). A branch
  checked out in another worktree (`GitBranch.worktree`, `nav_branch_elsewhere`) has a "worktree" badge (tooltip: the
  path); double-click / "Open its worktree" opens that worktree instead of a switch git would refuse, Delete is
  disabled; rename stays (git renames it in the other worktree too).
- **Worktrees** (navigation, last section so the saved collapse bits keep their meaning; `dialogs_worktree.cpp`,
  task bodies `nav_wt_run`): every worktree from `git worktree list` (main first, badges main / locked / missing,
  detail = branch or detached sha); double-click opens it as the current repository (`repo_select_path`: added to the
  list). Menu: open, Explorer / terminal / editor, copy path, lock / unlock, remove (never the main or the open one;
  confirmed; `GF_LOCAL_CHANGES` asks again before `--force`; a locked one must be unlocked first; a removed worktree
  leaves the repository list), prune when one is missing. "New worktree" (+, branch menus "New worktree from here..."):
  an existing free branch or a new branch from a base (a remote branch's new branch takes its name and tracks it),
  the folder defaults to `<main folder>-<branch>` next to the main worktree (`nav_wt_default_path`) and is checked
  like a clone destination (warning when inside the working tree), optionally opened when done.
- **Repository list and worktrees**: listed linked worktrees appear indented under their listed main worktree (folder
  icon); the relation comes from each folder's `.git` entry (`tb_repo_common_dir`: a "gitdir:" file + its
  `commondir`, no git process) read with the origin URLs, grouped by `tb_repo_group_worktrees` after the owner sort.
  A linked worktree whose main one isn't listed stays in place with a "worktree" badge. Switching with
  uncommitted changes asks "leave on <current>" (stash marked for the branch, F's banner restores it) or "bring to
  <target>". Push / publish of a branch that isn't checked out pushes `<branch>:<its upstream branch>` (or
  `--set-upstream origin <branch>`) through the same sync slot. Ahead / behind is shown for HEAD only (the snapshot
  has no per-branch track counts, §12).
- **Sync buttons** (`tb_sync_state`): no remote -> Push reads "Publish" (the publish dialog); detached / unborn ->
  Fetch only; no upstream or upstream gone -> "Publish" (`push --set-upstream origin`); behind -> Pull ↓N; ahead ->
  Push ↑N; diverged -> both counts + force push (▾ / right-click). Fetch also fetches `upstream` when present (forks),
  with `--prune`; a remote's menu in the navigation fetches just that remote.
  Pull runs without a mode first (the user's pull.rebase / pull.ff decide); git's "divergent branches" refusal
  (GF_DIVERGED) opens Merge / Rebase. GF_REJECTED / GF_STALE_LEASE open "pull first" / "fetch first" guidance,
  GF_AUTH on an https GitHub URL the sign-in suggestion. Force push = `--force-with-lease` with the snapshot's sha of
  the upstream tracking ref, confirmed unless `confirm_force_push` is off. While running, the toolbar shows a progress
  strip and a cancel x, the status bar the task's label + git's progress line. One sync per repository (a small slot
  table keyed by path): a running sync of one repository doesn't block another's buttons.
- **Auto fetch**: every `auto_fetch_minutes` since FETCH_HEAD's time (or the last attempt) for the selected
  repository, silent (an auth failure is shown once per session). Opening a repository that wasn't fetched for that
  long fetches right away (as Desktop).
- **Timers**: the idle loop sleeps until a message, so time-based work schedules a `WM_TIMER` with `repo_wake_at`
  (earliest due wins) instead of drawing frames: auto fetch, checks polling.
- **CI checks**: for HEAD when it is on the remote (upstream, not ahead) and gh has an account for origin's host;
  loaded once per sha and re-polled every 45 s only while pending and the window is in the foreground
  (`ghl_checks_due`); F5 loads them again (also finished ones) together with the pull request. Nothing ran -> no
  indicator. The popover lists name, state, duration and opens details URLs (http / https only; the tooltip names
  the host: they come from third-party CI apps). Its summary + Refresh stay on top and only the list scrolls (one
  scrollbar; the popover is at most 60 % of the window tall). `--demo-dialog checks` shows it with sample runs.
- **Pull requests**: the open PR of the branch is looked up (read task) when the branch or its remote sha changes and
  shown as a "#N" chip; Ctrl+R opens it, else the compare URL (`ghl_pr_target`: forks with behaviour "parent" target
  the parent's default branch, everything else origin's). An unpublished branch asks to publish first.
- **Forks**: a clone of a fork (gh_repo_info) gets `upstream` -> the parent (origin's protocol) fetched, then the
  "How are you planning to use this fork?" dialog writes `lwgh.forkBehavior` (`parent` / `self`). Banners offer
  adding a missing upstream and choosing the behaviour. "Update from default branch" fetches and merges
  `upstream/<parent default>` for "parent" forks, else `<remote>/<default>`.
- **Publish**: owner = the signed-in user or one of their orgs (`gh_orgs_list`), name cleaned to GitHub's
  characters, private by default. An existing "origin" must be explicitly re-pointed (checkbox) and is checked before
  anything is created on GitHub. Unborn branches only get the remote.
- **GitHub Enterprise**: when gh has accounts on other hosts, the clone dialog's list tab and the publish dialog
  show a host selector (`ghl_hosts`: github.com first, then gh's hosts); the list, orgs, sign-in and credentials
  follow the chosen host.
- **Sign-in**: an explanation dialog (the command, the one-time code, gh's "Authenticate Git" question), then
  `gh_auth_login` on a task with a waiting state (cancel kills the console), then the re-checked outcome; the app-wide
  login state is refreshed after.
- **Repository settings**: origin / upstream URLs (empty upstream removes it), fork behaviour, `.gitignore` as text
  (up to 64 KB), a local user.name / user.email override; loaded and applied on tasks (`tb_settings_*`).
- Dev: `--open <name>` opens a dialog / popup once the repository is ready (names in views.h; `repo-list` /
  `branch-list` focus the navigation filter, `nav-menu:<section>/<key>` opens a row's menu, `nav-stash:<n>` shows a
  stash); `run-*` / `clone-run:<url>` names start the real operations for live checks on scratch repositories.

## 7. Feature map (GitHub Desktop -> here)

| Desktop | Here (phase) |
|---|---|
| Add / create / clone repository, repository list with filter | navigation pane (L), dialogs (P2) |
| Clone from "GitHub.com" list | gh repo list (P2) |
| Publish repository | gh create + push (P2) |
| Changes: per-file and per-line selection, discard, ignore | P2 |
| Commit summary / description / co-authors / amend | P2 |
| Undo last commit | P2 |
| History, commit details, file diffs | P2 |
| Revert, cherry-pick, create branch / tag from commit, reset to commit, checkout commit | P2 |
| Branches: create / rename / delete / switch (leave / bring changes), merge, squash merge, rebase, compare | P2 |
| Fetch / pull / push / force push / publish branch, auto fetch, progress | P2 |
| Conflicts: list, ours / theirs, open in editor, continue / abort | P2 |
| Stash (Desktop: one per branch) | general stash list + "stash all changes" / restore (P2) |
| Fork behaviour, upstream remote | P2 |
| CI checks on the branch | P2 |
| Create / view pull request (browser) | P2 |
| Open in editor / shell / Explorer, view on GitHub | P1 (external) + P2 menus |
| Options: editor, shell, theme, git identity | P1 + P2 |
| Image diffs, split diff | split P1; image diff P3 (2-up / swipe / onion skin) |
| Avatars (beyond the account chip's), PR list, issues, interactive history rewriting | not planned |
| (not in Desktop) Linked worktrees: list, open, new / remove / lock / prune, branches checked out elsewhere | P4 |

## 8. Testing

- `lw-gh-tests`: unit tests of parsers on canned outputs (stored as string literals in the test files) plus
  integration tests that build throwaway repositories (`test_repo`, `test_bare_repo` as a local "origin") with an
  isolated config (`GIT_CONFIG_GLOBAL` = temp file, `GIT_CONFIG_NOSYSTEM=1`, fixed identity and dates -> stable shas).
- Every write operation gets a test against a temp repo (incl. a local bare remote for fetch / pull / push / clone).
- gh: canned JSON for parsing; live read-only calls only with `LWGH_ONLINE=1`; nothing ever creates GitHub
  repositories in tests.
- GUI: `--shot` screenshots for visual checks; a `--demo` mode (Phase 1) renders fixed sample data.
- Runner: every test in a child process of its own (`--one "<label>"` through `zc/proc`), `-j N` at a time (default
  half the logical processors, at most 8; `-j 1` = in-process). A child gets its own temp root from the runner
  (`LWGH_TEST_ROOT`), prints a `@@lwgh-test-result <checks> <failures>` last line, and is killed after 300 s; a crash
  / timeout / missing result line is a failure with the child's output. ~24 s parallel vs ~80 s serial (124 tests).
- **Scripted GUI** (`app/dev_script*.{h,cpp}`): `--script "<steps>"` / `--script-file <path>` runs steps between
  frames (syntax in `dev_script.h`): key chords (`io.AddKeyEvent`, released the next frame), `type:` text, `click:<label>`,
  `act:<name>[:<arg>]`, `open:` / `view:` (the `--open` / `--view` hooks), `wait:idle|<ms>`, `until:` / `expect:`
  conditions on the state, `state:<json>`, `shot:<png>`, `exit`. Exit code 0 ok, 2 failed step / expectation, 3 timeout
  (`--script-timeout`, 60 s); progress and failures (with the state JSON) go to stderr. While steps are left, real
  input is ignored and frames run back to back; the window opens at the bottom of the z-order, never activated.
  - `click:<label>` uses Dear ImGui's test-engine hooks (`IMGUI_ENABLE_TEST_ENGINE` on the imgui target in
    `simpbuild.sb`, no vendored edits): every item reports id + label + disabled + popup depth; the step
    activates the match with `ImGui::ActivateItemByID` (the same path as keyboard activation, so it works for buttons,
    menu items, radios, tabs, text fields), preferring the deepest popup and never an item behind an open modal. Custom
    widgets drawn with `InvisibleButton("##id")` name their item with `dev_item_label(text)` (toolbar buttons, tabs,
    banners' / empty states' actions, file list and filter list rows). `##id` labels match bare ids, `prefix*` a prefix.
    `hover:<label>` moves the mouse (`io.AddMousePosEvent`) to the center of the match (disabled ones too), for tooltip
    shots (`hover:Fetch*; wait:1500; shot:tip.png`); the hidden scripted window never takes the real cursor.
  - Named actions (`dev_script_actions.cpp`, `DEV_ACTION(fn, "name")` self-registration) cover what isn't a labelled
    item: selecting a changed file / diff lines by text, including / excluding files, discard-lines, commands by menu
    text, switching branches, navigation rows (`nav.activate` = double-click, `nav.click`, `nav.menu` by
    `<section>/<key>` or `<section>/#N`). A pending action is retried every frame until the script timeout.
  - `wait:idle` = no task (refreshes, diffs, network) and no repository opening for 3 frames and 400 ms (the watcher's
    300 ms debounce after a write). The state (`dev_script_state.cpp`) is one flat key table: repository, branch, head,
    ahead / behind, op, conflicts, changed files with their selection (`file:<path>` = all / none / partial), banners,
    dialog titles, error dialogs, labelled items; `until` / `expect` compare `key=v`, `key!=v`, `key~part`, `key!~part`.
  - The clipboard is in-process while scripting; OS file / folder pickers never open; a failed assert prints to stderr
    and exits instead of showing a message box (`--shot` runs too).
- **End-to-end tests** (`tests/test_e2e*.cpp`, helpers `tests/e2e.h`): start `sandcat.exe` from the test runner's
  folder (skipped with a note when it isn't built) with `--no-ini --repo <temp repo> --script ...`, an empty
  `GH_CONFIG_DIR` (never the user's GitHub login) and the tests' isolated git config, then check the repository with git
  and the final state JSON; a watcher thread fails the test if a GUI window becomes the foreground window. Flows: partial
  commit, amend + undo, discard lines, stash + restore, new branch leaving changes + switching back + restoring, merge
  conflict resolved with "use <branch> version" + continue, revert from History, fetch / pull / push / publish against a
  local bare origin, clone from a local path in the clone dialog, new branch bringing changes, the navigation pane
  (Ctrl+B + filter + Enter, switch by double-click and by context menu, remote branch checkout, stash shown + popped
  from its menu, tag checkout), and the harness's own exit codes. Run the debug build too: ImGui's asserts there caught two unbalanced Begin/EndDisabled and a cursor
  boundary bug the release build hid.
- `odr: unique type names` scans `src/` and `tests/` (path from `LW_SOURCE_DIR` in `simpbuild.sb`) and fails on a
  struct / enum / union / class name defined at namespace scope in two files outside anonymous namespaces.

## 9. Knowledge / pitfalls

- `git diff --no-index` exits 1 when files differ: not a failure.
- Porcelain v2 with `-z`: rename entries carry the original path as an extra NUL-terminated field.
- Unborn HEAD (new repo): no `HEAD` to diff / reset against; use the empty tree
  `4b825dc642cb6eb9a060e54bf8d69288fbee4904` (sha1 repos; sha256 repos: `git hash-object -t tree --stdin < NUL`).
- `LC_ALL=C` keeps git's messages English for the few we must recognise (e.g. "CONFLICT", "non-fast-forward").
- Progress comes on stderr with `\r` updates; only with `--progress` when stderr isn't a terminal.
- A git that waits for credentials on a console would hang forever without `GIT_TERMINAL_PROMPT=0`.
- The `gh` credential helper string is run by git's shell (sh): forward slashes and *single* quotes keep
  `C:\Program Files\...` intact; inside double quotes sh would still expand `$` and backticks of a folder name.
- gh 2.103: `gh auth status --json hosts` -> `{"hosts":{"<host>":[{state success|error|timeout, active, host, login,
  tokenSource, scopes "a, b", gitProtocol, error}]}}`, always exit 0 with `--json` (unknown `--hostname`: `{"hosts":{}}`
  plus a stderr note). Without `--json` (older gh) the text goes to stdout / stderr and exits 1 on any problem or when
  nothing is signed in; `gh/auth.cpp` falls back to parsing it when `--json` is an unknown flag.
- `gh api --paginate`: gh 2.103 merges array pages into one valid array, but object responses (check-runs) come back
  as pages back to back (`}{`); older gh also printed `][`. `gh_json_next_value` splits top-level values. A failed
  call exits 1 with GitHub's error body on stdout and `gh: <message> (HTTP nnn)` on stderr (`gh_http_status`).
- Check runs / combined status of an unknown or unpushed sha: HTTP 422 / 404 -> "no checks". The combined status
  says `"state":"pending"` even with zero statuses: only the entries count.
- `gh api` replaces `{owner}` / `{repo}` / `{branch}` in the path from the current directory's repository: every
  user-supplied path part is validated (owner / name / sha) or percent-encoded (branch: braces become `%7B` / `%7D`).
- `gh auth login --web` with `GH_PROMPT_DISABLED=1` only prints the URL (no browser), so sign-in runs with prompts in
  its own console. Interactive gh may also ask "Authenticate Git with your GitHub credentials?" (answering yes runs
  `gh auth setup-git` on the user's config - their choice; the app doesn't need it).
- `rev-parse --show-toplevel` / `--show-prefix` die in bare repos and inside `.git`, after printing the options
  before them: put them last in one `rev-parse` call and accept the partial output when `--is-bare-repository` /
  `--is-inside-git-dir` said true.
- `rebase-merge/interactive` exists for a plain `git rebase` too (merge backend, git >= 2.26): "interactive" can't be
  told from the git dir. Step n/m = `rebase-merge/msgnum` / `end` (`rebase-apply/next` / `last` for am).
- `refs/remotes/<remote>/HEAD` is created by fetch / push in recent git (`remote.<name>.followRemoteHEAD`); older git
  only on clone, hence the main / master fallback for the default branch.
- `%D` honours `--decorate=full` (full refnames, so a local branch named `origin/x` isn't taken for a remote one).
  `for-each-ref %(contents:subject)` (and log `%s`) join a multi-line first paragraph into one line.
- `git log --grep X --author Y` ANDs the two: "message or author" search = separate runs merged by sha.
- `git config --get` exits 1 when unset; `--unset-all` exits 5 when there was nothing to unset (neither is an error).
- `git remote -v` applies `insteadOf` rewrites (raw config doesn't); partial clones append ` [blob:none]` after
  `(fetch)`.
- `remote:` progress lines are padded with spaces (or end in `ESC[K` when stderr is a terminal); progress of small
  local operations (checkout "Updating files") is delayed and often never printed.
- `git push --porcelain` prints one `<flag>\t<src>:<dst>\t<summary> (<reason>)` line per ref on stdout (`!` rejected
  with `(non-fast-forward)` / `(fetch first)` / `(stale info)`, `=` up to date) and still exits 1 on rejection: a
  machine-readable way to tell rejection kinds apart. Deleting a ref the remote doesn't have succeeds (only
  `remote: warning: deleting a non-existent ref`).
- `git fetch` (2.48+) creates `refs/remotes/<remote>/HEAD` by default, so `branch -r` lists `origin` too.
- A killed `git clone` leaves its partial directory (git cleans up only when it exits by itself); `git_clone`
  removes what it created.
- Conflicts are a state: merge / rebase / cherry-pick / revert / stash pop exit 1 and report them on stdout. We call
  it "stopped with conflicts" when the failure isn't a recognised kind and `git ls-files -u` is non-empty.
- A cherry-pick whose change is already applied stops "now empty" with CHERRY_PICK_HEAD set (exit 1): the operation
  stays in progress until `--skip` / `--abort`.
- Commands taking paths run with `GIT_LITERAL_PATHSPECS=1` (file names like `:(glob)x` stay literal); refs / remotes /
  URLs starting with `-` are refused and positionals follow `--` (every porcelain command we use accepts it).
- `git diff --no-index` also exits 1 on errors ("error: Could not access 'x'"): exit 1 with empty stdout = failure.
- `---` / `+++` lines get a trailing TAB when the name contains a space; quoted names ("a/\303\244") still appear
  for control characters, `"` and `\` despite `core.quotepath=false`. Diff runs pin `--src-prefix=a/ --dst-prefix=b/
  --no-relative --no-textconv --no-ext-diff --submodule=short` against user config (noprefix, mnemonicPrefix,
  diff.relative, textconv, diff.submodule=log) and `diff.suppressBlankEmpty` makes empty context lines bare "\n".
- Pathspecs are globs by default (`[x].txt` matches `x.txt`): path lists run with `GIT_LITERAL_PATHSPECS=1`. Never
  run `git add -A` / `reset` / `restore` with an empty `--pathspec-from-file` (= the whole tree).
- `git apply` (working tree, no `--index`) converts through autocrlf / filters, so discard patches built from the
  LF diff apply to CRLF working files.
- Partial staging and the no-newline marker: a source line without a final newline that is no longer last in the
  resulting image is emitted as `-x \ No newline` + `+x` (it gains a newline instead of running into the next line).
- `git log --skip=N` walks (and parses) the N skipped commits: ~40 ms at the top, ~150 ms at 30k, ~500 ms at 120k
  (no commit-graph); formatting itself is ~8 us per commit, so few large pages beat many small ones. History pages
  continue from the frontier instead (§6.5, §12).
- `git log --stdin` with nothing on stdin lists HEAD (the default revision): never run it with an empty frontier.
- Every git process costs ~30-40 ms on this machine (process creation + Defender + git startup) before doing anything:
  the count of processes per refresh matters more than what most of them do.
- `for-each-ref %(upstream:track)` walks history per branch (~1 s at 1000 branches 50 commits apart) and
  `%(upstream:short)` looks up every candidate ref of every branch (~0.3 s at 1000 branches with packed refs); both
  are avoidable: ahead / behind of HEAD come from status, the short name by stripping `refs/remotes/`.
  `%(upstream:short)` also says `remotes/origin/x` when a local branch is named `origin/x`; stripping doesn't.
- `status --ignored=matching` lists a folder that matches an ignore pattern as one `! dir/` entry (git doesn't
  descend) at no measurable cost; a folder holding tracked files is never listed whole (git recurses into it), and a
  folder whose contents are all ignored without matching itself lists its files. `--ignored` needs untracked scanning
  (`-uno` disables both).
- With `GIT_OPTIONAL_LOCKS=0` status can't write the index, so `core.untrackedCache` and the fsmonitor token are
  never persisted by our refreshes: `core.fsmonitor=true` made our status slower (505 vs 270 ms on 100k files), not
  faster. Only the user's own `git status` updates them.
- `ProcOpts.max_stdout` stops reading after the chunk that passes the limit: the buffer can hold a little more than
  the cap; trim to the cap before using "what fits".
- Without any remote, `git_unpushed` lists every commit (nothing is on a remote): the History tab shows no unpushed
  markers then.
- `git update-ref -d HEAD` would delete HEAD itself on a detached HEAD; undoing a root commit deletes the branch ref
  (`symbolic-ref HEAD`) with the old sha as a guard.
- Refspecs / refs / paths built with `snprintf` into fixed buffers are checked for truncation: a cut
  `refs/heads/<long name>` is a valid ref name of *another* branch (push / delete would hit it). Too long = refused.
- `git config <key> <value>` stops option parsing at the key: a value starting with `-` is stored literally.
- The empty tree ids are constants (`git_empty_tree_id`: sha1 `4b825dc6...`, sha256 `6ef19b41...`); only the object
  format needs git (`rev-parse --show-object-format`, or `GitRepoInfo.object_format`).
- A diff stopped at `ProcOpts.max_stdout` reports `too_large` without knowing the file's status (MODIFIED / RENAMED
  are guesses); the list views have the real status from `status` / `diff-tree`.
- A conflicted `git stash pop` leaves no state file in the git dir (no operation "in progress"), only unmerged index
  entries, and keeps the stash; `git checkout --theirs` there means the stashed version.
- MERGE_MSG of a conflicted merge ends in `# Conflicts:` comment lines; commits use `--cleanup=whitespace`, so the
  merge message box strips '#' lines before committing.
- `ShellExecute "open"` on a repository file runs it when it is a program or script: "Open with default program"
  refuses `AssocIsDangerous` types.
- Git for Windows' system gitconfig (`C:/Program Files/Git/etc/gitconfig`) sets `pull.rebase=false`: there a
  diverged pull merges without asking; the merge / rebase dialog only appears where git refuses.
- `git branch -d` checks "fully merged" against the branch's upstream when it has one (else HEAD).
- `GetTempPath` may return an 8.3 short path (`ZZ_8MU~1`); git answers `--show-toplevel` with the long one: compare
  paths by what git says, not by string.
- A remote branch is "remote only" when no local branch tracks it and none has its name; `git switch -c x --track
  origin/x` then creates the local one.
- CreateProcess runs a `.bat` / `.cmd` through cmd.exe, which re-parses the whole command line: `&`, `|`, `%` in an
  argument (a file name) run commands whatever the quoting. Only `.exe` / `.com` are started, even by full path.
- Windows drops trailing dots / spaces of a name (`a.exe.` opens `a.exe`) and maps `CON`, `NUL`, `COM1`, `LPT1.txt`
  (any extension, also below a folder) to devices; `name:stream` is an alternate data stream. Git trees can carry
  all of these (and `..\` inside one name): paths from git are checked (`zc/pathsafe.h`) before the file system,
  Explorer or the shell sees them.
- `SetFileAttributes` and `CreateFile` follow links; `FindFirstFile` on `link\*` lists the target. Deleting code
  checks every folder on the way for reparse points and removes a link itself instead of descending into it.
- An environment inherited from a git hook or alias carries `GIT_DIR` / `GIT_INDEX_FILE` / `GIT_WORK_TREE`: every
  git call would then work on that repository. `GIT_GLOB_PATHSPECS=1` plus our `GIT_LITERAL_PATHSPECS=1` makes git
  refuse ("incompatible"). `git_run` clears them.
- `ext::<command>` remote URLs run the command (git's default `protocol.ext.allow` is never, but a user config may
  allow it); clone adds `-c protocol.ext.allow=never`, which reaches submodule clones through
  `GIT_CONFIG_PARAMETERS`.
- Unprivileged symlinks need Developer Mode; junctions (FSCTL_SET_REPARSE_POINT on an empty folder) don't, which is
  how `tests/test_security.cpp` builds "a folder in the repository that points outside".
- SHFileOperation with FOF_ALLOWUNDO deletes files it can't recycle (too big for the bin, network / removable drive)
  for good under FOF_NOCONFIRMATION, or asks with a shell dialog (FOF_WANTNUKEWARNING) owned by the calling thread.
  IFileOperation calls the sink's PreDeleteItem first: TSF_DELETE_RECYCLE_IF_POSSIBLE is missing exactly when the item
  would be destroyed, and a failing return stops the operation before it (`tests/test_recycle.cpp` checks this on
  `\\localhost\<drive>$`, which has no Recycle Bin).
- `git rebase --continue` refuses a `git am` session ("It looks like 'git am' is in progress"), although both use
  `rebase-apply/`: `rebase-apply/applying` tells them apart and `git am --continue / --skip / --abort` drive it.
- ImGui labels end at "##" (the rest is the ID; "###" replaces the whole ID): a branch named `a##b` in a MenuItem /
  Button label shows "a" and changes the ID. A zero-width space between the '#' (Inter has U+200B, zero advance)
  keeps the display and defuses the marker. Modal titles here are drawn up to "##" too.
- ImGui's BeginDisabled fades a filled button and its text together (alpha 0.38): primary buttons became unreadable
  on every theme. Pushing Style.Alpha back to `DisabledAlphaBackup` inside the disabled block restores full alpha for
  custom muted colors.

## 10. Decision log

- 2026-12-04 - Project set up from peregrine-decomp's conventions: clang-cl + Ninja + lld presets, C-style
  data-oriented C++, ImGui + Win32 + D3D11, GUI and CLI as separate exes, glob per area, self-registering tests and
  CLI commands. Name `lw-gh-gui` (exes `lw-gh-gui.exe`, `lw-gh-cli.exe`, `lw-gh-tests.exe`).
- 2026-12-04 - git via the installed `git.exe` (machine-readable output), not libgit2 / own implementation: no
  library dependency, and hooks, LFS, credential helpers, config, signing and new git features behave exactly as in
  the user's terminal (GitHub Desktop does the same with a bundled git).
- 2026-12-04 - GitHub login and API via the installed `gh` (not vendored): it already handles login, tokens,
  Enterprise hosts; no HTTP / OAuth code here, no OAuth app registration. git HTTPS auth to GitHub hosts uses gh as a
  per-call credential helper (§6.3) instead of requiring `gh auth setup-git`.
- 2026-12-04 - v1 GitHub features: clone from the user's repositories, publish, CI checks, forks / upstream;
  pull requests only as browser links (create / view).
- 2026-12-04 - Fixed Desktop-like layout instead of docking: fewer, larger panes; docking adds nothing here.
- 2026-12-04 - Fonts embedded as plain RCDATA (ez-pc-bench style), not peregrine's zstd-packed resources.
- 2026-12-04 - GUI foundation: tasks = a few worker threads over a fixed slot table (writes FIFO per repository
  key, reads concurrent, callbacks in completion order on the UI thread, cancelled tasks still get their callback to
  free their data); external programs start through `proc_spawn` (detached, no job) with settings command lines
  split into arguments and `{path}` substituted per argument; VS Code is started as its `Code.exe` (its `code` on
  PATH is a `.cmd`).
- 2026-12-04 - Commits and annotated tags use `--cleanup=whitespace`, not `strip`: there is no comment template in
  a GUI, and `strip` silently drops message lines starting with `#` ("#123 fixes ...").
- 2026-12-04 - One `GitIdentity` (git/config.h); commit.h reuses it (two same-named structs = silent ODR corruption).
- 2026-12-04 - Scripted GUI windows (`--script`, `--shot`) are created `WS_EX_NOACTIVATE`: shown without activation
  and behind everything was not enough - with eight end-to-end tests running, Windows occasionally handed one of them
  the activation when the foreground window closed (the e2e focus watch caught it 2 times in ~10 full runs; 0 in 9
  runs after the change).
- 2026-12-04 - `proc_run` never returns while a pipe helper thread runs: after the grace waits it cancels their
  pending synchronous I/O (CancelSynchronousIo) until they exit. A process that broke away from the job can hold a
  pipe end forever; closing a synchronous pipe handle under a pending ReadFile can block, and the threads use the
  caller's buffers.
- 2026-12-04 - Backend cleanup: `core/text.h` holds the string-table / list / builder / bounded-copy helpers
  (`git_text_*`, `GitStrList`, `git_read_file`, `gh_text_add`, `gh_copy` stay as thin wrappers for existing callers);
  `GitFailKind` / `GitOutcome` / `GitOpResult` live in `git/git.h`; one-fact helpers (`git_out_line`,
  `git_head_branch`, `git_head_commit`, `git_object_format`, `git_empty_tree_id`) replace per-file copies; tests run
  one process per test; an ODR test guards type names.
- 2026-12-04 - `ProcOpts.max_stdout`: the one-file diff runners stop git once its output passes `DiffOpts.max_bytes`
  (kill + `too_large`) instead of buffering a huge diff first.
- 2026-12-04 - Changes selections: kept by path, carried over changed diffs line by line, verified by diff hash on the
  worker at commit / discard time (refuse instead of guessing). Non-recyclable drives are detected up front
  (GetDriveType: only fixed local drives have a Recycle Bin) and get an explicit in-app "Delete permanently".
- 2026-12-04 - History pages by `--skip` (since P2: frontier continuation) of a fixed tip sha (as planned), not a
  `rev-list` of all shas first: the first screen appears after one small `git log`, and infinite scrolling (Desktop's
  model) needs no total count.
  Cherry-pick "onto a branch" = switch (refusing uncommitted changes) + cherry-pick, one write task; Desktop drags.
- 2026-12-04 - Toolbar (H): pull honours the user's pull config and asks merge / rebase only when git refuses;
  squash merge commits right away with git's SQUASH_MSG (as Desktop); "update from default branch" fetches first;
  fork behaviour lives in the repository's git config (`lwgh.forkBehavior`), not in our settings; time-based work
  wakes the idle loop with a WM_TIMER (`repo_wake_at`) instead of drawing frames.
- 2026-12-04 - Security review (P3, [SECURITY.md](SECURITY.md)): untrusted names are checked by kind in one place
  (`zc/pathsafe.h`: repository-relative paths, absolute paths for the shell, "would run" file types, web URLs) and
  every launch / delete / write path goes through it; deletes refuse links on the way (`git_worktree_path_w`);
  `git_run` clears redirecting `GIT_*` variables; no batch files ever; `ext::` / `fd::` URLs refused; format
  functions are compiler-checked (`PRINTF_FMT`). Repository config / hooks stay "as git runs them" (documented).
- 2026-12-04 - No askpass mode: SSH passphrases and host-key confirmations stay with ssh-agent / a terminal
  (`ssh-add`, `ssh -T git@host` once). GitHub over HTTPS needs no prompt; an in-app prompt would show
  server-controlled text (keyboard-interactive) in trusted-looking UI and pop up during background fetches; and it
  can't be tested without an SSH server. Failures keep ssh's message (`GF_AUTH` for publickey).
- 2026-12-04 - Scripted GUI tests click items by label through Dear ImGui's own test-engine hooks + `ActivateItemByID`
  (compile define only, nothing vendored edited) instead of synthesized mouse positions or per-dialog hooks: robust
  against layout / DPI, works in every dialog and menu, one `dev_item_label` line for custom widgets. Named actions
  only where there is no item (diff lines, virtual list rows). `LWGH_DEV_CHANGES` is gone (its options are actions).
- 2026-12-04 - Performance (P2, §12): the snapshot is built in parts (`RepoPart`) with its independent git calls on
  up to 4 threads, and repository opening overlaps them. File-system events refresh only the parts their paths can
  affect (working files -> status only); unchanged parts are copied from the previous snapshot; write tasks,
  activation and F5 still refresh everything (global config / identity changes outside the repository can't be
  watched). Events under ignored paths are dropped (from `status --ignored=matching`). `.git/config`,
  `.git/info/exclude` and the stash reflog now trigger refreshes; `refs/prefetch` / notes no longer do.
- 2026-12-04 - Branch list without `%(upstream:track)` / `%(upstream:short)`: `GitBranch.ahead` / `behind` are now
  only set on the HEAD branch (from status; no view read them for other branches), `upstream_gone` comes from the ref
  list, and the short upstream name is `refs/remotes/` / `refs/heads/` stripped (also when a local branch shadows the
  name, where git would say `remotes/origin/x`). The CLI `branches` command still shows track info for every branch.
- 2026-12-04 - History pages after the first continue from the frontier (`git log --stdin`) instead of `--skip`
  (supersedes the `--skip` part of the entry above): same rows, ~3x faster at 150k deep, and the cost no longer grows
  with depth. Symmetric ranges keep `--skip`.
- 2026-12-04 - Output caps against hostile repositories (P3 finding): log pages / searches 128 MiB (complete commits
  kept), one-file diffs 256 MiB when the caller has no limit, `git_diff_revs_all` 256 MiB, blobs the caller's max or
  1 GiB, `gh api` 16 MiB / 128 MiB paginated. Status keeps `-uall` (Desktop's behaviour; `-unormal` only saved
  ~10 % on the 100k-file tree) and no untracked-cache / fsmonitor advice (our lock-free status can't use them).
- 2026-12-04 - Polish (P4): while an operation is in progress or files are unmerged the commit box and the include
  checkboxes are hidden (the conflicts view's Continue commits). Recycle Bin moves from the GUI use
  `git_recycle_paths_ex` (IFileOperation + progress sink vetoing permanent deletes) and ask in-app; the old
  SHFileOperation function stays for other callers. Image diffs decode with WIC on a worker and keep one texture pair
  (the one on screen); one sync per repository instead of one app-wide. Disabled primary buttons get their own muted
  colors instead of ImGui's alpha fade. User strings in ImGui labels go through `ui_label_esc`.
- 2026-12-04 - Density (dense power-user tool instead of Desktop's roomy panes): body text 13 px Inter and 13 px
  Cascadia Mono at 100 %, FramePadding 6,3 (19 px controls), ItemSpacing 6,3, WindowPadding 6,4, scrollbar 10 px. The
  strip sizes panes share are named in `theme.h` (`theme_row_height` 20, `theme_header_height` 25,
  `theme_toolbar_height` 29, `theme_tab_height` 24, `theme_banner_height` 23, `theme_statusbar_height` 21,
  `theme_section_pad` 8, `theme_gap` 6, `theme_icon_size` 13; DPI * zoom, whole pixels) so the layout and the views line
  up without own constants. Lists are one line per row (commits: subject + small ref badges, dim author, "3d" age,
  unpushed arrow), diff rows text + 3 px with gutters sized to the digits, banners one line (cut text in a tooltip),
  the commit detail header two lines plus a foldable body, the commit box summary / 3-line description (grows while
  focused) / one toggle row / slim button, conflicts one row per file, empty states small, dialogs ~12 % narrower with
  tighter padding and no reserved blank areas.
- 2026-12-04 - Layout (L, supersedes "fixed Desktop-like layout"): Desktop's three dropdown buttons (repository
  picker, branch picker, sync button) are replaced by one always-visible toolbar row of icon + label commands, a
  navigation pane (repositories, branches, remotes, tags, stashes; filterable, context menus, "+" per section), a
  middle list pane and a status bar (§6.6). Reasons: the user asked for a busier, more compact client with fewer
  popups; a picker costs a click and hides the state (ahead / behind, other branches, stashes, tags) that the pane
  shows all the time. Ctrl+T / Ctrl+B now focus the navigation filter on that section (Enter switches / opens), so
  the keyboard flow stays. The toolbar row and status bar draw from plain state structs and the navigation from
  section callbacks, so `--demo` renders the same widgets. Default window 1100 x 680, minimum 760 x 480. Toolbar
  groups drop their labels instead of wrapping when the window is narrow.
- 2026-12-04 - Navigation in two panels (L): the one scrolling list with one filter became a REPOSITORIES panel on
  top and a BRANCHES & REFS panel (branches, remotes, tags, stashes) below, split by a draggable line (`nav_split`),
  each with its own header strip, filter, cursor and scrolling. Reason: the user asked for it; a long branch / tag
  list no longer pushes the repositories out of view, and filtering one does not hide the other. Ctrl+T / Ctrl+B
  focus the respective panel's filter.
- 2026-12-04 - Size, tooltips, themes (supersedes the numbers of "Density"): the dense layout read too small, so
  everything is ~10-15 % larger at 100 %: body text and Cascadia Mono 14 px, FramePadding 7,4 (22 px controls),
  ItemSpacing 7,4, WindowPadding 7,5, scrollbar 11 px; `theme_row_height` 23, `theme_header_height` 28,
  `theme_toolbar_height` 33, `theme_tab_height` 27, `theme_banner_height` 26, `theme_statusbar_height` 24,
  `theme_section_pad` 9, `theme_gap` 7, `theme_icon_size` 14; default window 1200 x 750. ImGui has no tooltip padding
  of its own (tooltips take WindowPadding at Begin), so every tooltip goes through `theme_tooltip` /
  `theme_tooltip_begin` (10,7 padding, 3 px between lines, wrapped at 34 em) instead of `ImGui::SetTooltip`; the main
  menus' popups get 9,6. Themes are only "Follow system", "Dark" and "Light" (a combo in Options, three items in
  View > Theme): the named color schemes (Solarized, Monokai, Dracula, Nord, Gruvbox, ...) were dropped as unasked-for
  surface; an ini / `--theme` id that no longer exists means "system".
- 2026-12-04 - Second security review (multi-agent, SECURITY.md): a fetched tag can't stand in for a branch
  (`git_branch_ref`: full refname only when shadowed, so merge messages stay short); GitHub follow-up calls only for
  GitHub hosts and the fork "upstream" built from validated names, never from API URLs; working-tree reads and
  `.gitignore` writes never follow links (`git_worktree_open`); images only through the built-in WIC decoder of the
  extension (WebP dropped: its decoder is a Store codec); the editor fallback opens non-allowlisted files in Notepad
  instead of their default program; wt runs as `wt -d .` (it splits arguments on `;`); dialogs bind to the
  repository they opened for (`UiRepoBind`); one heap context per file watcher; DLL search hardened; CLI output
  filters control characters.
- 2026-12-04 - Shared code from libzcomms (git submodule, `third_party/libzcomms`): `src/core` types / vec / arena /
  hashmap / strpool / sort / timer / json / file / proc / pathsafe, `ext_split_command` and the shell-open helpers,
  the settings-file and known-folder lookups, and the GUI shell pieces (D3D11 device, title bar, placement, PNG
  capture, file dialogs, fonts, colours, key chord names) are the library's. Our behaviour is kept through its
  options: `proc_run` with `PROC_BREAKAWAY_OK | PROC_JOB_OPTIONAL` (git / gh), `DPI_TRUST_PARAMS`, Alt+Space
  suppressed, `PLACEMENT_SHOW_BOTTOM` for scripted runs, `QUIET_ABORT`. libzcomms stays at its published `dev`: the
  hardening of the second security review that it doesn't have lives in `src/core` on top of it - `core/hashkey.h`
  (`key64` / `key64_str`: hash map keys from untrusted text mixed with a per-process seed, since zc's slot function
  is fixed) and `core/opencheck.h` (`path_would_run` = zc's `path_opens_as_program` + the extra types and
  `.{CLSID}`, `path_plain_document`, `path_ok_for_program`). `src/core` also keeps `Err` and the text tables; the
  test harness stays ours (the parallel runner walks the registry).
- 2026-12-05 - libzcomms 9ef6e97 (its security review + our hardening merged in): seeded HashMap slots and the stricter
  open checks (`path_opens_as_program` with the extra types and `.{CLSID}`, `path_plain_document`,
  `path_ok_for_program`) are the library's, so `core/hashkey` and `core/opencheck` are gone and keys are plain
  `hash64`. The portable ini must pass `filetrust_portable_check`; WM_DPICHANGED uses the hardened default (no
  `DPI_TRUST_PARAMS`: the system's own message gives the same result); default-program opens go through
  `shell_open_ex`.
- 2026-12-05 - The toolbar's account chip shows the account's GitHub avatar: one unauthenticated GET of
  `https://avatars.githubusercontent.com/<login>?s=<px>` (zc/http.h, linked as `zc_net`; login checked to
  `[A-Za-z0-9-]{1,39}` before it goes into the URL; no token or cookie ever sent), at most 2 MiB, decoded only by the
  built-in WIC decoder the bytes' signature names (PNG / JPEG / GIF), centre-cropped and scaled to the drawn size on a
  read task. github.com accounts only (Enterprise avatars need auth), never in scripted runs (tests stay offline),
  not retried after a failure. The chips themselves became flat status-bar-style segments (the rounded pills read
  as heavy next to the toolbar buttons).
- 2026-12-05 - Linked worktrees: a worktree is opened as a repository of its own (one session per working tree, as
  before), not as a mode of its main one; the navigation's WORKTREES section and the branch rows lead there. The
  shared git dir gets its own watcher when it is outside the working tree (refs, config, stash and the worktree's own
  index / HEAD changed elsewhere were otherwise only seen on activation); FETCH_HEAD is read per worktree. The
  repository list derives "worktree of" from `.git` / `commondir` files instead of a git call per listed folder.
- 2026-12-05 - Self-update via `libextupdate` (git submodule `third_party/libextupdate`, GUI only, reusing libzcomms):
  checks `0xrsp/sandcat-vcs-gui` releases with unauthenticated HTTPS requests (`LW_VERSION_STR`, single-exe asset
  digests) on `libextupdate`'s own background worker thread, waking the loop with `PostMessageW(hwnd, WM_NULL, 0, 0)`
  so startup checks keep idle CPU at 0 % and never run in scripted or `--demo` runs. `extup_init` runs after
  `settings_init` (for `skip_tag`) and before window creation, `extup_check(0)` at the end of `ui_init` when enabled,
  and `extup_shutdown()` as the last call in `wWinMain`. Prompt is a `ui_modal` (`src/app/update.*`); silent startup
  errors / up-to-date / disabled states never pop up a dialog. Settings ("Check for updates on startup", `skip_tag`,
  manual "Check for updates") live in Options > Advanced and Help > Check for updates; `updated_to` surfaces as a
  dismissible success banner.
- 2026-12-05 - Switched the build system from CMake + Ninja to simpbuild (`simpbuild.sb`, with `require libzcomms third_party/libzcomms` and `require libextupdate third_party/libextupdate`): removes `CMakeLists.txt`, `CMakePresets.json`, and `cmake/*.cmake`; builds into
  `build/sb-debug/` and `build/sb-release/`.
- 2026-12-07 - Syntax colors in diffs from `libcodeedit` (git submodule `third_party/libcodeedit`, only its pure
  `ce_core`, GUI only, reusing libzcomms): language from the path (`editor_lang_for_path`), each line lexed once per
  layout with `hl_lex_line` (old / new sides carry their own lexer state, reset at every hunk), drawn in color runs over
  the visible columns; unselected lines of a partial commit stay dimmed. Colors are libcodeedit's editor palette, so
  diffs read the same as in Overseer and Peregrine.

## 11. Open questions

- Stash model: Desktop's one-stash-per-branch vs a general stash list - starting with a general list plus a
  per-branch "stashed changes" entry when a stash's message marks it as ours.

## 12. Measured (P2, 2026-12-04)

Data: `tools/perf_data.ps1 -Root <dir>` builds `gitgit` (clone of github.com/git/git: 83k commits, 4.9k files, 1020
tags), `bigtree` (100k tracked files 5 levels deep, 1000 modified + 1000 untracked files, a 10 MB file with every
10th line changed, an ignored `out/` of 5000 files, a commit touching 20k files), `branches` (20k commits, 1000 local
branches each tracking an `origin/` branch 50 commits behind and 1 diverged, packed refs) and `history` (208k commits,
a merge every 25). Times: `lw-gh-cli bench <repo>` (median and min of N runs, ms); GUI: `lw-gh-gui --repo` timed from
outside (window handle, `--shot --exit`), CPU / memory from the process. Ryzen 7 250 (16 threads), Windows 11,
Defender on, git 2.56.1; other agents were building in parallel most of the time, so medians carry noise (min is the
better guide); "before" = dev at 186d777 (GUI) or the bench's emulation of the old serial snapshot (same calls, same
formats).

Snapshot refresh (whole `repo_snap_build`, median / min ms):

| Repository | Before: 9 calls serial | Full, 4 threads | Watcher: status only |
|---|---|---|---|
| gitgit | 403 / 340 | 164 / 116 | 64 / 60 |
| branches (1000 + 1000 remote) | 1464 / 1304 | 116 / 95 | 45 / 41 |
| bigtree (100k files) | 577 / 559 | 252 / 238 | 226 / 223 |
| history (208k commits) | 453 / 399 | 145 / 108 | 35 / 35 |

Single calls (median ms; every git process costs ~30-40 ms here before doing anything):

| Call | gitgit | branches | bigtree | history |
|---|---|---|---|---|
| status (`-uall`; `--ignored=matching` the same within noise) | 63 | 47 | 222 | 35 |
| for-each-ref, before (`track` + `:short`) | 32 | 966 | 40 | - |
| for-each-ref, `track` without `:short` | 34 | 775 | 35 | - |
| for-each-ref, neither (now) | 36 | 57 | 34 | - |
| tags (`--sort=-creatordate`) | 54 (1020 tags) | 39 | 33 | - |
| stash list / remotes / identity / unpushed | 30-37 | 39-42 | 33-37 (unpushed 100: no upstream = 2 calls) | - |
| recent branches before (2 calls) | 65 | 86 | 68 | - |

History (`git log` + parse, median ms; continued = `--stdin` from the frontier of the rows above):

| Page | gitgit | history (208k) |
|---|---|---|
| first 300 | 57 | 40 |
| 10000 after 20k rows: `--skip` / continued | 189 / 195 | - |
| 10000 after 50k rows: `--skip` / continued | 200 / 174 | - |
| 10000 after 150k rows: `--skip` / continued | - | 604 / 149 |

git/git's pack makes `--skip` cheap (~10-30 ms per 50k skipped); the fast-import history (and big real ones without
a commit-graph) pays ~3 us per skipped commit. Scrolling the GUI's History to the end of the 208k commits (`--view
history,end,...`): 11-16 s before, 3.7-4.3 s after; ~131 MB private either way (pages + rows; 0.6 KB per commit).

Diffs (bigtree): the 10 MB file with 20k changed lines, `git_diff_worktree` unlimited 237 ms (180k diff lines; with the
views' 5 MiB cap it is `too_large` from the file size alone, 0.1 ms); commit detail of the 20k-file commit
(`diff-tree --raw --numstat -M`) 634 ms; `git_diff_revs_all` of it 710 ms (capped at 256 MiB now).

GUI (`lw-gh-gui --repo gitgit`, 3 runs each, before / after): window shown 146 / 147 ms after process start; idle
(minimized, 15 s after the first snapshot): 0.0 ms CPU both, 44-46 MB private, 55 MB working set, 28 threads; until
`--shot --exit` (open + snapshot + gh login check + settle frames + exit): 2.2-2.8 s / 2.1-2.2 s.

Not done / not worth it here: untracked cache and fsmonitor (can't be persisted by a lock-free status, §9);
`-unormal` (Desktop lists every untracked file; it saved ~10 % on bigtree); a smaller status for watcher events
(status is the one call that must run; the 100k-file tree's cost is git's index lstat walk).
