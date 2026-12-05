cmake_minimum_required(VERSION 3.29)
project(lw-gh-gui LANGUAGES C CXX RC)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    message(FATAL_ERROR "Build with clang-cl (see CMakePresets.json)")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

# Common flags for all our targets. Baseline x86-64-v2 (SSE4.2 + POPCNT, the Windows 11 24H2 floor).
add_library(lw_flags INTERFACE)
target_compile_options(lw_flags INTERFACE /EHs-c- /GR- /clang:-march=x86-64-v2 /clang:-mtune=generic /utf-8 /Zc:__cplusplus)
target_compile_definitions(lw_flags INTERFACE
    _HAS_EXCEPTIONS=0 WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)

add_library(lw_warnings INTERFACE)
target_compile_options(lw_warnings INTERFACE /W4 -Wno-missing-field-initializers -Wno-unused-parameter)

# Dear ImGui, docking branch (vendored, warnings off)
set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS)
target_compile_options(imgui PRIVATE /W0)
target_link_libraries(imgui PRIVATE lw_flags)

# libzcomms (git submodule third_party/libzcomms): the shared core / fs / os / ui code (zc/*.h). Added after our
# `imgui` target so zc_ui builds against it (same defines, no IMGUI_USE_WCHAR32).
add_subdirectory(third_party/libzcomms EXCLUDE_FROM_ALL)

# libextupdate (git submodule third_party/libextupdate): self-update from GitHub releases (GUI only; reuses libzcomms).
add_subdirectory(third_party/libextupdate EXCLUDE_FROM_ALL)

# Core: everything that isn't UI (shared by GUI, CLI and tests). Each area is one directory under src/, picked up by
# glob so parallel work on different areas never touches this file (docs/DESIGN.md §5).
set(LW_CORE_DIRS core git gh)
set(LW_CORE_GLOBS "")
foreach(dir ${LW_CORE_DIRS})
    list(APPEND LW_CORE_GLOBS src/${dir}/*.cpp)
endforeach()
file(GLOB_RECURSE LW_CORE_SRC CONFIGURE_DEPENDS ${LW_CORE_GLOBS})
add_library(lw_core STATIC ${LW_CORE_SRC})
target_include_directories(lw_core PUBLIC src)
target_link_libraries(lw_core PUBLIC lw_flags zc_core zc_fs zc_os PRIVATE lw_warnings)

# CLI commands (src/cli/cmd_*.cpp) self-register with CLI_CMD; a static library linked with /WHOLEARCHIVE keeps them.
file(GLOB LW_CLI_CMD_SRC CONFIGURE_DEPENDS src/cli/cmd_*.cpp src/cli/cli.cpp)
add_library(lw_cli_cmds STATIC ${LW_CLI_CMD_SRC})
target_link_libraries(lw_cli_cmds PUBLIC lw_core PRIVATE lw_flags lw_warnings)

# Extra build pieces: one cmake/*.cmake each, so areas don't edit this file.
file(GLOB LW_EXTRA_CMAKE CONFIGURE_DEPENDS cmake/*.cmake)
foreach(f ${LW_EXTRA_CMAKE})
    include(${f})
endforeach()

# .rc files aren't dependency-scanned: rebuild when the fonts / manifest change.
set_source_files_properties(src/app/gui.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/app/app.manifest;${CMAKE_SOURCE_DIR}/third_party/inter/Inter-Regular.ttf;${CMAKE_SOURCE_DIR}/third_party/inter/Inter-Medium.ttf;${CMAKE_SOURCE_DIR}/assets/icon.ico;${CMAKE_SOURCE_DIR}/src/app/version.h")
set_source_files_properties(src/cli/app.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/src/app/app.manifest;${CMAKE_SOURCE_DIR}/assets/icon.ico")

# GUI: every src/app/*.cpp.
file(GLOB LW_GUI_SRC CONFIGURE_DEPENDS src/app/*.cpp)
add_executable(lw-gh-gui WIN32 ${LW_GUI_SRC} src/app/gui.rc)
target_link_libraries(lw-gh-gui PRIVATE lw_core zc_ui zc_net extupdate imgui lw_flags lw_warnings d3d11 dxgi dwmapi comdlg32 shell32 ole32 uuid)
target_link_options(lw-gh-gui PRIVATE /MANIFEST:NO)
set_target_properties(lw-gh-gui PROPERTIES OUTPUT_NAME sandcat)    # the app is called Sandcat (window, About, exe)

# CLI: dev / test front end over the same git / gh layers (src/cli/).
add_executable(lw-gh-cli src/cli/main_cli.cpp src/cli/app.rc)
target_link_libraries(lw-gh-cli PRIVATE lw_cli_cmds lw_flags lw_warnings)
target_link_options(lw-gh-cli PRIVATE /MANIFEST:NO "/WHOLEARCHIVE:lw_cli_cmds.lib")

# Tests: every tests/*.cpp; tests self-register with TEST(fn, "label") (tests/test.h).
file(GLOB LW_TEST_SRC CONFIGURE_DEPENDS tests/*.cpp)
add_executable(lw-gh-tests ${LW_TEST_SRC} src/cli/app.rc)
target_include_directories(lw-gh-tests PRIVATE tests)
target_link_libraries(lw-gh-tests PRIVATE lw_core lw_flags lw_warnings)
target_link_options(lw-gh-tests PRIVATE /MANIFEST:NO)
