# lw-gh-gui

A lightweight native Windows git / GitHub client with GitHub Desktop's everyday workflow — repositories, changes with
per-line commits, history, branches, sync, conflicts, stash, forks and CI status — in one small exe built on
Dear ImGui. It drives the installed [Git for Windows](https://git-scm.com/download/win) and
[GitHub CLI](https://cli.github.com) (`gh auth login` is the sign-in).

Status: in development, see [docs/PLAN.md](docs/PLAN.md). Design: [docs/DESIGN.md](docs/DESIGN.md).

## Build

Needs Windows 11, LLVM (`clang-cl`, `lld-link`, `llvm-rc` on `PATH`), CMake ≥ 3.29, Ninja, Visual Studio (only for
the MSVC headers / libraries) and the Windows SDK. No `vcvars`.

```
cmake --preset release
cmake --build --preset release -- -j 6
```

`build/release/` then holds `lw-gh-gui.exe` (GUI), `lw-gh-cli.exe` (dev / test CLI) and `lw-gh-tests.exe`.

## Run-time requirements

- git 2.35 or newer on `PATH` (or set in Options)
- GitHub CLI on `PATH` (or set in Options), signed in with `gh auth login` for GitHub features

## License

MIT, see [LICENSE](LICENSE). Third-party code in `third_party/` keeps its own licenses (Dear ImGui MIT, Inter OFL 1.1).
