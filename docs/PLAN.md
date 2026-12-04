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

### E `gui-foundation` - layout, tasks, widgets, options (done, merged 2026-12-04)

Owns `src/app/*` except `main_gui.cpp` (may add flags there), `src/core/proc.*` additions for detached launch
(`proc_spawn` for editors / terminals: no wait, no capture).

Landed: theme diff / badge colors, layout + `views.h` stubs (one file per view), tasks, widgets (file list, diff
view, commit message, filter list popup, banners, modal + error dialog, progress button), hotkeys, Options dialog,
external launches, `--demo` / `--demo-dialog <name>` / `--split` / `--shot-after`, the repository session
(`app/repo.*`: snapshot, refresh triggers incl. the watcher, GitHub info) wired to the toolbar, Changes list +
read-only diff and the state / stash / identity / gh banners.

## Phase 2 - features (3 workstreams in parallel, after Phase 1 is merged)

Shared GUI files have one owner each; the others make only small additive edits there (new functions / fields,
listed in their report) and the orchestrator resolves merges: `file_list.*`, `diff_view.*`, `commit_box` -> F;
a commit-list widget (new) -> G; `repo.*`, `repo_logic.*`, `tasks.*`, `hotkeys.cpp` handlers, `layout.*`, `app.h`,
`views.h`, `widgets.*`, `filter_list.*`, `modal.*` -> H. Logic that runs git (the task bodies) goes in `*_logic.cpp`
files without ImGui so `cmake/tests_app.cmake` can compile them into `lw-gh-tests` for tests.

### F `changes` - owns `view_changes.cpp`, `view_conflicts.cpp`, `commit_box.cpp` (+ new files of its own) (done)

Landed: `changes_logic.*` / `conflicts_logic.*` (store + task bodies, tests in `tests/test_changes_logic.cpp`),
Changes list with multi-selection (`file_list.*`), per-file / per-line selection kept across refreshes, diff with line
selection + context menus (`diff_view.*`: right-click menu), commit / amend / co-authors / undo banner, discard (files,
lines, hunk, all; Recycle Bin or an explicit permanent delete on drives without one), ignore, open / reveal / copy
path, stash all + "Stashed changes" view (`changes_stash.cpp`), identity prompt (`changes_dialogs.cpp`), conflicts
view + in-progress banners. Open follow-ups:

- Co-authors are plain "Name <email>" lines (no GitHub user lookup); the commit draft is shared by all repositories.

### G `history` - owns `view_history.cpp`, `view_compare.cpp` (+ new files of its own) (done, branch `history`)

Landed: `commit_list.*` (virtual two-line commit rows, badges, unpushed arrow, keyboard, paging signal),
`history_logic.*` (paged list model, details, operations; tests), `history_feed.cpp`, `history_detail.cpp` (header +
files + diff pane), `history_actions.cpp` (context menu + dialogs), History and compare views, `--view` dev steps.

Notes for F: `history_stash_view(index, sha)` (views.h) draws stash@{index} as a pseudo-commit (files + diffs) into
the current region - call it from the Changes content when the stash entry is selected. Ops that stop with conflicts
switch to the Changes tab (`g_app.tab`) and rely on the conflicts view / state banners.

### H `toolbar-github` - owns `toolbar.cpp`, `dialogs_repo.cpp`, `dialogs_branch.cpp`, `github_ui.cpp` (+ new files)

Landed (2026-12-04, branch `toolbar-github`): repository picker, add / create / clone / remove / alias, publish,
branch picker + branch dialogs, sync button with auto fetch, CI checks + pull request, gh banners + sign-in, fork
behaviour, repository settings (DESIGN.md §6.7). Its open items landed in Phase 3 (P2: partial refreshes; P4:
Enterprise hosts, F5 re-polls checks).

## Phase 3 - hardening and polish (4 workstreams in parallel)

Ownership: P1 owns `app/dev_script.*` (new) and `main_gui.cpp` flags, and may add one-line hooks in views; P2 owns
`repo.*`, `repo_logic.*`, `history_logic.*` paging and git-layer performance internals; P3 owns fixes in `src/core`,
`src/git`, `src/gh` and security-relevant app code it finds (small, listed); P4 owns `theme.*`, the view files and
dialogs for UI fixes, `diff_view.*` (image diffs), assets / README. Overlaps are merged by the orchestrator.

### P1 `dev-script` - scripted GUI input + end-to-end tests (done, branch `dev-script`)

Landed: `--script` / `--script-file` (`app/dev_script*.{h,cpp}`, DESIGN.md §8; `LWGH_DEV_CHANGES` replaced by actions,
`--open` / `--view` also as `open:` / `view:` steps) and `tests/test_e2e*.cpp` (11 tests). Open:

- `--demo-dialog` stays a start-up flag (demo mode is chosen before the first frame), not a step.
- New views / dialogs: label custom `InvisibleButton` widgets with `dev_item_label` so scripts can click them.

### P2 `perf` - big repositories (done, branch `perf`)

Landed (DESIGN.md §12): `tools/perf_data.ps1` (git/git clone, 100k-file tree, 1000 branches, 208k commits),
`lw-gh-cli bench`, snapshot parts built concurrently + partial refreshes from classified watcher events, ignored-path
event filter, branch list without per-branch track walks, history frontier continuation, repository open overlapped
with the first snapshot, output caps (log, diffs, blobs, `gh api`). Open:

- Linked worktrees: the watcher only sees the working tree; ref / HEAD changes in the common git dir outside it
  arrive with the next activation or write task (watch `GitRepoInfo.common_dir` too).
- A "many untracked files - add a .gitignore?" banner (P4 / view): `RepoSnap.status` has the count; status with
  `-uall` lists every file of an untracked build folder until it is ignored.
- Status on 100k files is ~250 ms of lstat inside git (index refresh); only the user's own fsmonitor / untracked
  cache could cut it, and our lock-free status can't persist either (DESIGN.md §9).

### P3 `security` - review + fixes (done, branch `security`)

Landed: [SECURITY.md](SECURITY.md) (threat model, defences, limitations), `core/pathsafe.*`, hardened launches /
deletes / `.gitignore` / clone / `git_run` env / credential helper / `gh api`, `tests/test_security.cpp`; askpass
decided against (DESIGN.md §10). Its follow-ups landed (P2: output caps; P4: checks host, `##` in labels).

### P4 `polish` - UI and features (done, branch `polish`)

Landed: commit box + include checkboxes hidden while resolving (`conflicts_resolving`), readable disabled primary
buttons (`theme_primary_push`), summary as wide as the description (counter inside), no blank picker rows, `git am`
continue / skip / abort (`GSEQ_AM`), per-repository sync state, F5 re-polls checks + the pull request,
`git_recycle_paths_ex` (IFileOperation sink, in-app "delete permanently?"), History "Amend commit"
(`commit_box_amend`) and SQUASH_MSG prefill after History's staged squash, image diffs (`image_view.*`: 2-up / swipe /
onion skin), whole-word change emphasis, app icon (`assets/`, `tools/make_icon.ps1`) + version resource + About,
GitHub Enterprise host choice in clone / publish, README + `docs/img`, checks details host in the tooltip, `##` in
names kept in labels (`ui_label_esc`). Open:

- Image diffs: animated GIFs show their first frame; no zoom / pan for images larger than the pane (scaled to fit);
  SVG is text (diffed as text).
- The clone dialog's URL tab expands `owner/name` on github.com only (the host selector is on the GitHub tab).

## Phase 4 - compact UI (2 workstreams in parallel)

### L `layout2` - three-pane layout, toolbar row, navigation, status bar (done, branch `layout2`)

Owns `layout.*`, `actionbar.cpp`, `statusbar.cpp`, `chrome.h`, `nav*.{h,cpp}`, `icons.*`, `toolbar.cpp`,
`toolbar_ui.h`, `dialogs_repo.cpp`, `dialogs_branch.cpp`, `github_ui.cpp`, `ui.cpp`, `views.h`, `app.h`, `hotkeys.*`,
`main_gui.cpp` (window size), `dev_script_actions.cpp`, the e2e tests it changes. Landed (DESIGN.md §6.6): default
window 1100 x 680 / minimum 760 x 480, one toolbar row (sync / branch / open / pull request groups, checks + account
chips, progress strip + cancel), the navigation pane (repositories, branches, remotes, tags, stashes; filter,
Ctrl+T / Ctrl+B, context menus, "+" per section, stash in the right pane), compact Changes / History tabs, banners on
top of the content pane, the status bar, compact empty states, `--size`, `nav.*` dev actions, `tests/test_nav_logic.cpp`
+ `tests/test_e2e_nav.cpp`. Open:

- Ahead / behind badges only for HEAD (the snapshot reads no per-branch track counts, DESIGN.md §12); a lazily loaded
  `for-each-ref %(upstream:track)` for the visible rows could add them.
- The navigation has no drag & drop (branch onto branch = merge, as some clients do) and no multi-select.
- Tags have no "+" (creating a tag is in History's commit menu).

### Not planned yet / notes

- History "View on GitHub" for a commit is untested against a live GitHub remote (URL from `gh_url_html`).
- Co-authors without GitHub user lookup; one commit draft shared by all repositories; no graph lanes in History.
- One serial test run hung ~6 min in "remote clone cancel removes partial dir" before the `proc_run` fix
  (2026-12-04: pending pipe reads cancelled, helper threads always joined); if it recurs, capture a dump.