# DLL planting (docs/SECURITY.md): statically imported DLLs that aren't KnownDLLs (d3d11, dwmapi, D3DCOMPILER_47, ...)
# are loaded from System32 only, never from the exe's folder (a portable exe often sits in Downloads). Run-time loads
# are restricted in wWinMain / wmain (SetDefaultDllDirectories). ImGui's gamepad support (LoadLibrary of xinput by
# bare name) isn't used.
target_link_options(lw_flags INTERFACE /DEPENDENTLOADFLAG:0x800)
target_compile_definitions(imgui PRIVATE IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
