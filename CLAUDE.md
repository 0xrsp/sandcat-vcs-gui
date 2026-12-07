# lw-gh-gui

Lightweight native Windows git / GitHub client with GitHub Desktop's feature set: C++ / simpbuild / clang-cl, Dear ImGui
for the GUI, the installed `git.exe` for every git operation and the installed GitHub CLI (`gh.exe`) for GitHub
login and API calls. Architecture and knowledge live in [docs/DESIGN.md](docs/DESIGN.md) — read it first and keep it
updated (decision log §10). What is left to do is in [docs/PLAN.md](docs/PLAN.md): remove items when they land.
Conventions follow `K:\source\peregrine-decomp` (and its origin `K:\source\ez-pc-bench`).

## Git

- Branches: all work happens and stays on `dev` (agents: their own branch in a worktree, merged into `dev`). Don't
  merge into `main` (and never commit to it) unless the user asks for it.
- Do NOT add yourself as co-author: no `Co-Authored-By` trailer, no "Generated with Claude" lines.
- Commit messages: short one-line subject. Omit the body unless genuinely needed; then keep it to a few lines.

## Code style

- C-style C++: procedural, data-oriented. Plain structs + free functions, flat arrays indexed by `u32` ids,
  static tables instead of class hierarchies.
- Light C++ only: `std::atomic`, `constexpr`, `enum class`/plain enums, default member initializers,
  occasional small templates/lambdas where they clearly simplify. Fixed-width types (`u8`..`u64`, `f32`).
- Avoid: inheritance/virtuals, exceptions (`/EHs-c-`), RTTI, iostreams, smart pointers, STL containers,
  hidden allocations. Prefer `Vec<T>` (`zc/vec.h`), arenas (`zc/arena.h`), fixed arrays.
- Results of git / gh parsing are flat tables (`Vec<Rec>`) with strings as `u32` offsets into one text buffer
  owned by the same result (see `git/diff.h`); entities reference each other by index, never by pointer.
- Every byte from git, gh, the network or a repository's files is untrusted: bounds-check while parsing; malformed
  output degrades with an error message, never crashes or hangs.
- Child processes only through `zc/proc.h` (`git_run` / `gh_run`): never `system()`, never a shell, never a
  `.bat`/`.cmd`. Arguments are passed as an array, never built into a command string. Executables are found on
  PATH only (never the current or repository directory).
- Network / slow git work never runs on the UI thread (DESIGN.md §6.5).
- No central lists to edit: `simpbuild.sb` picks up sources per directory by glob (`src/{core,git,gh}/**/*.cpp` join
  `lw_core`, `src/app/*.cpp` the GUI, `src/cli/cmd_*.cpp` the CLI, `tests/*.cpp` the test runner); tests self-register
  with `TEST(fn, "label")` (`tests/test.h`), CLI commands with `CLI_CMD(...)` (`src/cli/cli.h`).
- ODR: types local to one `.cpp` go in an anonymous namespace; header types are unique project-wide (area prefix
  when a short name is taken).
- Use Win32 APIs directly. No dependencies beyond Dear ImGui and Inter (vendored), libzcomms / libextupdate / libcodeedit
  (submodules; libcodeedit only for `ce_core` syntax highlighting in diffs, `#include "ce/<name>.h"`), the Windows
  SDK, and the external `git` / `gh` executables without discussing first.
- Shared code comes from libzcomms (`third_party/libzcomms`, `#include "zc/<name>.h"`: types, vec, arena, json,
  hashmap, strpool, str, proc, shellopen, pathsafe, appdirs, gfx, win_style, placement, fonts, colors, chord, ...).
  Don't copy its code back into `src/`; libzcomms itself is not changed from here (the submodule is only bumped).
  HashMap slots are seeded inside the library (plain `hash64` keys are fine); open / launch checks are
  `zc/pathsafe.h` (`path_opens_as_program`, `path_plain_document`, `path_ok_for_program`). What this app needs beyond
  it lives in `src/core/`: `Err` and the text tables.
- Code should be clean and readable: short files per area, clear names, comments only where intent isn't obvious.

## Build

- simpbuild + clang-cl + lld, no vcvars needed:
  `simpbuild build -c release` (release, `build/sb-release/`) or `simpbuild build` (debug, `build/sb-debug/`). Pass
  `-j 6` (agents working in parallel worktrees: `-j 3`) if needed and never run two heavy builds at once in the same
  tree.
- Keep both debug and release builds warning-free.
- Tests: `build/sb-release/lw-gh-tests.exe [filter...] [-v] [-k]` (filter = substring of test labels; `-k` keeps the
  temp repos). Tests create throwaway repositories under `%TEMP%\lw-gh-tests\<pid>` with an isolated git config
  (never the user's). Tests that need the network or a GitHub login are skipped unless `LWGH_ONLINE=1`.
  Must pass before committing finished work.
- Verify with the CLI: `build/sb-release/lw-gh-cli.exe help` lists commands (`env`, `status <repo>`, `log <repo>`, ...).
- GUI: `build/sb-release/sandcat.exe`. Dev flags: `--repo <path>`, `--theme system|dark|light`, `--ini <file>` / `--no-ini`,
  `--shot <file.png> --exit` (PNG of the window after the first frames settle; scripted runs use no ini and ignore
  real input), `--demo` (sample data through the real widgets), `--demo-dialog <name>` (options, error, confirm,
  shortcuts, about, repo-list, branch-list, welcome, history, checks, huge, binary, large), `--split`, `--shot-after <ms>`
  (no shot before then: lets a test change files while the GUI runs), `--view <steps>` (History tab with a real
  `--repo`: `history,row:3,menu`, `dialog:reset`, `filter:text`, `compare:<branch>,compare-ahead`, `stash:0`, ...),
  `--open <name>` (a real dialog / popup once the `--repo` is open: clone, publish, settings, branch-list (the
  navigation filter), nav-menu:branches/main, nav-stash:0, sync-progress, ...; names in `src/app/views.h`; pair it
  with `--shot-after 2500`), `--size <w>x<h>` (window size in 100 % px; default 1200x750, min 760x480),
  `--script "<steps>"` /
  `--script-file <path>` (scripted input, syntax in `src/app/dev_script.h`: `wait:idle; click:Create branch;
  hover:Fetch*; type:topic; Ctrl+Enter; act:changes.select:a.txt; act:nav.activate:branches/main; expect:branch=main;
  state:s.json; shot:x.png; exit`; exit code 0 /
  2 failed / 3 timeout; the end-to-end tests in `tests/test_e2e*.cpp` use it). Screenshots: capture only the app window
  (PrintWindow), never the whole screen; write them to the session scratchpad, not the repo.
- Never touch the user's real repositories or GitHub account in tests: create temp repos; online / gh tests use a
  throwaway repository only with the user's explicit OK.
- Don't rewrite source files through PowerShell `Get-Content`/`Set-Content` (garbles UTF-8). Use the Edit tool
  or `[IO.File]::ReadAllText/WriteAllText`.
- Vendored code in `third_party/` is never edited by hand (libzcomms: only bump the submodule to a published
  commit); update procedure in `third_party/README.md`. Fresh clones need `git submodule update --init`.
