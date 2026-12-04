# Third-party code

| Library | Version | Source | Files kept |
|---|---|---|---|
| Dear ImGui (MIT) | v1.93.1-docking (`144727f`) | https://github.com/ocornut/imgui | core sources + headers (no `imgui_demo.cpp`), `backends/imgui_impl_win32.*`, `backends/imgui_impl_dx11.*`, LICENSE.txt |
| Inter (font, SIL OFL 1.1) | 4.1 | https://github.com/rsms/inter/releases/tag/v4.1 | `Inter-Regular.ttf`, `Inter-Medium.ttf`, LICENSE.txt — embedded in the GUI exe via `src/app/gui.rc` |

Both copied from `K:\source\peregrine-decomp\third_party` (same versions).

Update:

- ImGui: copy the same files from a newer `vX.Y.Z-docking` tag.
- Bump the table, rebuild both presets warning-free.

Not vendored, required at run time: Git for Windows (`git.exe`, ≥ 2.35) and the GitHub CLI (`gh.exe`), found on
PATH or at the paths set in Options.
