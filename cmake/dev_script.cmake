# Scripted GUI input (src/app/dev_script*.cpp, docs/DESIGN.md §8): ImGui's test-engine item hooks give the script every
# item's id + label (click by label). The define changes no struct layout; the hooks cost one bool test per item and
# only run while a --script is active.
target_compile_definitions(imgui PUBLIC IMGUI_ENABLE_TEST_ENGINE)
# The end-to-end tests (tests/test_e2e*.cpp) start lw-gh-gui.exe from the build folder: build it with them. Deferred:
# lw-gh-tests is defined after the cmake/*.cmake includes.
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL add_dependencies lw-gh-tests lw-gh-gui)
