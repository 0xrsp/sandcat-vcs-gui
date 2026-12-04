# lw-gh-gui - Plan

Architecture and decisions: [DESIGN.md](DESIGN.md). This file lists the work by phase, who owns which files, and
what "done" means. Remove items as they land; keep the open ones accurate.

Work runs in parallel: each workstream is one agent in its own git worktree (`.claude/worktrees/<name>`, branch
`<name>` from `dev`), building in its own `build/` with `-j 3`. A workstream only creates / edits the files it owns
(plus new tests / CLI commands of its area); anything it needs from another area is requested, not edited. The
orchestrator merges finished branches into `dev` (`git merge --no-ff`), rebuilds both presets and runs the tests.

## Phase 0 - base (done, orchestrator)

Repository, presets, CMake (glob per area), vendored ImGui + Inter, `core/` primitives, `core/proc` (child
processes), `git/git.h` + `git/run.cpp` (`git_run`), `git/diff.h` (DiffFile types), `gh/gh.h` + `gh/run.cpp`
(`gh_run`, credential helper string), CLI registry + `env` command, test harness with temp-repo helpers, GUI shell
(`main_gui.cpp`, `settings.*`, `theme.*`, placeholder `ui.cpp`).

## Phase 1 - backends + GUI foundation (5 workstreams in parallel)

Every backend function: synchronous, thread-safe (called from worker threads; no globals besides `g_git` / `g_gh`),
takes a repository path (`const char* repo`), fills a result struct (one `*_free` to release), and follows
`core/err.h`: `bool fn(..., Err* err)` with git's / gh's message on failure (`git_err` / `gh_err`). Long operations
take `std::atomic<bool>* cancel` and a `ProgressFn` + user pointer (`core/err.h`).

### A `git-read` - repository, status, history, refs, config (done, merged 2026-12-04)

Owns `src/git/{repo,status,log,refs,config}.{h,cpp}`, `src/cli/cmd_{repo,status,log,refs,config}.cpp`,
`tests/test_{repo,status,log,refs,config}.cpp`.

- repo: open / discover (toplevel, git dir, common dir, bare, unborn HEAD, detached HEAD, object format, shallow),
  `git init -b <branch>`, repo state (merge / rebase n/m with onto + branch / cherry-pick / revert / bisect) from git
  dir files, is-path-a-repo check for "add repository".
- status: porcelain v2 parser (branch header incl. upstream + ahead / behind, ordinary / rename-copy / unmerged /
  untracked entries, XY, modes, submodule flags, rename origin) + the conflict kind of unmerged entries
  (both modified, added by both / us / them, deleted by us / them) + conflict marker count of a working file.
- log: paged commit list (`--skip/-n`, any rev or range, optional path), fields: sha, parents, author / committer
  name + email + time + tz, subject, body, decorations (`%D` parsed into refs); unpushed set (`@{u}..HEAD`); commit
  detail: full message + changed files (`diff-tree -r -z -M --root --numstat` + name-status, merges vs first parent).
- refs: local + remote branches (`for-each-ref`: name, sha, upstream, track ahead / behind / gone, committer date,
  subject), tags, HEAD branch, default branch (`refs/remotes/<remote>/HEAD`, else main / master), ahead / behind
  between any two refs, recent branches (from the HEAD reflog checkout entries).
- config: get / set / unset (local / global), user.name / user.email, remotes list (name, fetch / push URL).
- CLI: `status`, `log`, `show`, `branches`, `tags`, `remotes`, `state`, `config`.

### B `git-diff` - diffs, partial staging, commit, discard (done, merged 2026-12-04)

Owns `src/git/{diff,patch,index,commit}.{h,cpp}` (diff.h types are fixed; additions OK), `src/cli/cmd_{diff,index,commit}.cpp`,
`tests/test_{diff,patch,index,commit}.cpp`.

- diff: the parser (unified diff -> DiffFile: hunks, lines, line numbers, `\ No newline`, binary, renames / copies,
  mode changes, submodules, new / deleted files, CRLF kept, invalid UTF-8 kept as bytes, size / line limits ->
  `too_large`) and the runners of DESIGN.md §6.4 (working file vs HEAD, untracked, commit file, any two revs, `-w`,
  context lines). Raw blob / working file bytes for later image diffs.
- patch: `DiffSelection` (bitset over lines; only `+` / `-` selectable; helpers: all, none, toggle line, toggle
  hunk, state all / none / partial) and patch building for (a) staging the selection and (b) discarding it
  (reverse apply), incl. new / deleted files and no-newline edges.
- index: stage / unstage whole files (paths via stdin), apply a patch to the index, "prepare index for commit" from
  a list of (path, selection), discard whole files (tracked: restore from HEAD; untracked: Recycle Bin) and
  selected lines, append to `.gitignore`.
- commit: commit with message on stdin, amend, co-author trailers, returns new sha; undo last commit
  (soft reset; root commit -> unborn); identity check (missing user.name / email -> specific error).
- CLI: `diff`, `stage`, `unstage`, `commit`, `discard`, `commit-lines` (commit only given line numbers of a file).

### C `git-ops` - branches, merge family, stash, tags, network (done, merged 2026-12-04)

Owns `src/git/{branch,merge,stash,tag,remote,progress}.{h,cpp}`, `src/cli/cmd_{branch,merge,stash,tag,remote}.cpp`,
`tests/test_{branch,merge,stash,tag,remote,progress}.cpp`.

- branch: create (from any ref, optional checkout), rename, delete (force; remote branch via push --delete),
  switch (`git switch`, detach to commit, create tracking branch from remote branch), switch with uncommitted
  changes: "leave on current branch" (stash tagged for the branch) / "bring along" / refuse.
- merge: merge (`--no-edit`; squash -> staged result for a commit), rebase onto, cherry-pick (one / many), revert,
  reset (soft / mixed / hard), continue / abort / skip for each in-progress operation, conflict helpers (ours /
  theirs incl. delete conflicts, mark resolved), "update from default branch".
- stash: list (with which branch / whether ours), push (incl. untracked, message, specific paths), pop, apply,
  drop, files of a stash (name-status; per-file diffs come from B's two-rev diff).
- tag: create (lightweight / annotated) at any commit, delete, push one tag / delete remote tag.
- remote: fetch (one / all remotes, prune, tags), pull (honours `pull.rebase` / `pull.ff`; diverged -> clear
  error), push (set-upstream, force-with-lease, follow-tags), clone (branch, into dir, recurse submodules),
  remote add / remove / rename / set-url; all with `--progress` parsed (`progress.*`: phase + percent -> one
  overall fraction and a line of text) and cancel; credential override passed in by the caller (`GitRun.cred_*`).
- CLI: `checkout`, `branch-new`, `branch-rename`, `branch-delete`, `merge`, `rebase`, `cherry-pick`, `revert`,
  `reset`, `abort`, `continue`, `stash`, `tag`, `fetch`, `pull`, `push`, `clone`, `remote`.
- Tests use `test_bare_repo` as origin: clone, push, fetch, pull, diverged pull, force-with-lease rejection,
  conflicts in merge / rebase / cherry-pick + resolve + continue / abort.

### D `gh` - GitHub through the CLI (done, merged 2026-12-04)

Owns `src/gh/{auth,user,repos,remote_url,checks,pulls}.{h,cpp}`, `src/cli/cmd_gh*.cpp`, `tests/test_gh*.cpp`.

- auth: per-host status (signed in, login, token source, scopes, active), sign-in by opening a console running
  `gh auth login --web --git-protocol https --hostname <host>` (returns when it exits), `gh_auth_for_url`: the
  `GitRun.cred_host / cred_helper` pair for a remote URL when its host is a gh host.
- user: login, name, id, public email; the noreply email (`<id>+<login>@users.noreply.<host>`).
- remote_url: parse https / scp-like / ssh URLs -> host, owner, name; build https / ssh clone URLs.
- repos: the user's repositories for the clone dialog (owner, collaborator, org member; paginated; name, owner,
  private, fork, archived, description, clone URLs, default branch, pushed at), one repository's info (default
  branch, fork + parent, permissions, html URL, visibility), the user's orgs, create a repository (user or org;
  name, description, private) -> clone URL, fork a repository (and wait until it exists).
- checks: check runs + legacy statuses for a sha merged into one list + aggregate state.
- pulls: open PR for a head branch (number, URL, base); compare URL for "create pull request".
- CLI: `gh-auth`, `gh-user`, `gh-repos`, `gh-repo`, `gh-checks`, `gh-pr`, `gh-url` (no command creates or forks
  repositories unless `--yes` is given).
- Tests: canned JSON parsing, URL parsing; live read-only tests only with `LWGH_ONLINE=1`.

### E `gui-foundation` - layout, tasks, widgets, options

Owns `src/app/*` except `main_gui.cpp` (may add flags there), `src/core/proc.*` additions for detached launch
(`proc_spawn` for editors / terminals: no wait, no capture).

- theme: diff colors (added / removed line + gutter backgrounds, word-level emphasis, hunk header, selected-line
  marker), file status colors (added, modified, deleted, renamed, conflicted, untracked) replacing peregrine's
  listing `Syntax`; Cascadia Mono for diffs.
- layout: menu bar, toolbar row of three wide dropdown buttons + right-side area, left sidebar with
  Changes / History tabs and a draggable splitter (width saved), content area, banner strip. Each region calls a
  view function declared in `app/views.h` with stub bodies in one file per view (`view_changes.cpp`,
  `view_history.cpp`, `toolbar.cpp`, `dialogs.cpp` ...), so Phase 2 workstreams own separate files.
- tasks: `app/tasks.*` per DESIGN.md §6.5 (worker threads, progress, cancel, per-repo write serialization,
  completion callbacks on the UI thread, wake-up via WM_NULL).
- widgets: virtualized file list (tri-state checkboxes, status badge, dim directory + bright file name, context
  menu hook, keyboard up / down / space), diff view (unified + split, line numbers, gutter click / drag to select
  lines, hunk header click toggles the hunk, horizontal scroll, tabs expanded, CRLF / no-newline markers, binary
  and too-large placeholders, copy), commit message box (summary with length hint + description), filterable
  list popup (for repository / branch pickers), banners with action buttons, modal dialog helper, error dialog,
  progress button.
- hotkeys table (Desktop's keys: Ctrl+1 / Ctrl+2 tabs, Ctrl+T repository list, Ctrl+B branch list,
  Ctrl+Shift+N new branch, Ctrl+P push, Ctrl+Shift+P pull, Ctrl+Shift+T fetch, Ctrl+Enter commit, Ctrl+, options,
  Ctrl+Shift+F show in Explorer, Ctrl+Shift+A open in editor, Ctrl+` open in shell, Ctrl+Shift+G view on GitHub,
  Ctrl+R create PR, F5 refresh, Ctrl+= / Ctrl+- / Ctrl+0 zoom) printed in menus.
- Options dialog (git / gh paths with detected versions, editor / shell commands, theme, diff prefs, auto fetch,
  confirmations, clone folder); open in editor / shell / Explorer / browser helpers.
- `--demo` flag: sample repository data + a sample DiffFile rendered through the real widgets (screenshots).
- After A merges (orchestrator sends the go): `app/repo.*` repository session (DESIGN.md §6.5: snapshot built on a
  worker, adopted in `ui_poll`, refresh triggers incl. ReadDirectoryChangesW watcher) wired to the layout.

## Phase 2 - features (3 workstreams in parallel, after Phase 1 is merged)

### F `changes` - owns `view_changes.cpp`, `view_conflicts.cpp`, `commit_box.cpp` (+ new files of its own)

Changes list over the snapshot's status with per-file / per-line selection (kept by path across refreshes), diff of
the selected file with line selection, commit (prepare index + commit as one task), amend, co-authors, undo last
commit banner, discard (file / selected lines / all, confirm, Recycle Bin), ignore file / extension, open / reveal /
copy path, stash all changes + restore / discard the stash entry, conflicts mode (marker counts, ours / theirs,
open in editor, mark resolved, continue / abort) and in-progress banners, missing identity prompt.

Notes from B: line selection only on the diff loaded without `-w` and with default context (a `-w` diff gives
patches that don't apply; with "hide whitespace" on, show the diff read-only or reload without `-w` for
selecting). `git_index_prepare_commit` must get every changed file (paths not listed keep whatever is staged).
Partially discarding all lines of a new file leaves an empty file; removing it is the whole-file discard. Run
Recycle Bin discards so a possible "delete permanently?" shell prompt has the main window as owner (or detect
non-recyclable paths first and ask in-app).

### G `history` - owns `view_history.cpp`, `view_compare.cpp` (+ new files of its own)

Paged virtual commit list (filter by message / author / sha), unpushed + tag markers, commit header + file list +
diff, context menu (revert, cherry-pick onto a branch, create branch / tag here, reset to (confirm hard), checkout
commit, copy sha, view on GitHub), compare branch view (ahead / behind lists, merge / rebase into current), stash
contents view.

### H `toolbar-github` - owns `toolbar.cpp`, `dialogs_repo.cpp`, `dialogs_branch.cpp`, `github_ui.cpp` (+ new files)

Repository picker (grouped by owner, filter, add existing / create new / clone, remove, alias), clone dialog
(GitHub list via gh + URL tab, destination, progress, fork -> upstream + fork behaviour), create repository dialog,
publish dialog (owner / org, name, description, private), branch picker (default / recent / other, filter, new,
rename, delete, switch-with-changes prompt, merge / squash / rebase), sync button (publish branch / fetch / pull N /
push N, force push confirm, progress + cancel, last fetched, auto fetch), CI checks indicator + list, create / view
PR, gh sign-in banner + flow, Repository / Branch menus, repository settings (remotes, ignored files, fork behaviour,
identity).

Notes from D: keep one `GhAuthStatus` per refresh (in the snapshot / app state) and pass it to `gh_auth_for_url`
(null makes it run `gh auth status` per call). The sign-in console closes as soon as gh exits: the dialog must say
what happened afterwards (re-checked status, exit code), and tell the user that gh may ask "Authenticate Git with
your GitHub credentials?" (either answer works here; "yes" edits their global git config). Check fetching can take
seconds on busy repos (~2 MB for cli/cli): poll only on a worker, only while visible and pending.

## Phase 3 - hardening and polish (parallel, after Phase 2)

- Big-repo performance pass (status / log / diff on a large clone; virtual lists; no work per frame beyond drawing).
- Scripted GUI checks (`--keys`-style dev input like peregrine-decomp) for the main flows.
- Security review: argument handling, paths from git output, untrusted repository content (hooks run as git
  runs them - by design), gh output.
- Image diffs (WIC: PNG / JPG / GIF / BMP side by side), word-level diff emphasis if not done.
- SSH askpass dialog (DESIGN.md §11), app icon, README with screenshots, debug preset warning-free.
- Cleanup: move the shared text-buffer / string-list helpers (`git_text_add`, `GitStrList`, `git_read_file` in
  `git/repo.h`, `gh_text_add` / `gh_copy` in `gh/gh.h`, and any static copies in B / C) into one `core/text.h`.
- `git_branches` asks `%(upstream:track)` for every branch: measure on repos with hundreds of branches.
- Dedupe C vs A: `git_seq_in_progress` / C's current-branch helper -> A's `git_repo_state_read` / `GitRepoInfo`.
  `GitFailKind` / `GitOpResult` move from `git/progress.h` to `git/git.h` (they are general results).
- `gh_auth_for_url` returns a `GitRemoteAuth` directly; the CLI's host check (`cmd_remote.cpp`) uses it; a small
  `src/cli/cli_net.h` replaces the extern declarations shared by `cmd_branch.cpp` / `cmd_tag.cpp` / `cmd_remote.cpp`.
- Parallel test runner (`-j N`, one process per test like peregrine-decomp): the suite takes ~75 s serially.
- ODR test (like peregrine-decomp `tests/test_odr.cpp`): fail on a type name defined in two headers / non-anonymous
  `.cpp` scopes (B and A both defined `GitIdentity`; caught at merge).
- `g_checks` / `g_failures` atomic (B's tests check from 4 threads).
- Commit / rev diffs: honour `max_bytes` before reading all of git's output (stream + stop), not after.
- Dedupe B's `diff_head_unborn` / `diff_empty_tree` with A's `GitRepoInfo.unborn` / object format.
- GUI: label conflict choices by branch name, not "ours / theirs" (they swap meaning in a rebase).
