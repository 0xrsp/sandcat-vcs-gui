# Third-party code

| Library | Version | Source | Files kept |
|---|---|---|---|
| Dear ImGui (MIT) | v1.93.1-docking (`144727f`) | https://github.com/ocornut/imgui | core sources + headers (no `imgui_demo.cpp`), `backends/imgui_impl_win32.*`, `backends/imgui_impl_dx11.*`, LICENSE.txt |
| libzcomms | submodule (`841f476`, libzcomms `dev`) | https://github.com/0xrsp/libzcomms | the whole repository (imported via `third_party/libzcomms/libzcomms_ui.sb`, areas zc_core / zc_text / zc_fs / zc_os / zc_net / zc_ui); its vendored ImGui is not used (ours is defined first) |
| libextupdate | submodule (`18e5ff3`) | https://github.com/0xrsp/libextupdate | the whole repository (imported via `third_party/libextupdate/libextupdate.sb`, target `extupdate` linked into the GUI only); its nested `third_party/libzcomms` is not initialized (reuses ours) |
| Inter (font, SIL OFL 1.1) | 4.1 | https://github.com/rsms/inter/releases/tag/v4.1 | `Inter-Regular.ttf`, `Inter-Medium.ttf`, LICENSE.txt — embedded in the GUI exe via `src/app/gui.rc` |

Both copied from `K:\source\peregrine-decomp\third_party` (same versions).

Update:

- ImGui: copy the same files from a newer `vX.Y.Z-docking` tag.
- Bump the table, rebuild both debug and release builds warning-free.
- libzcomms: `git -C third_party/libzcomms fetch` + `checkout <commit>` (a commit on GitHub, never a local one), commit the new submodule pointer; rebuild both
  debug and release builds warning-free and run the tests. Its `docs/MIGRATION.md` lists behaviour settings per app.

Not vendored, required at run time: Git for Windows (`git.exe`, ≥ 2.35) and the GitHub CLI (`gh.exe`), found on
PATH or at the paths set in Options.
