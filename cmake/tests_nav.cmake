# Navigation pane logic without ImGui (tests/test_nav_logic.cpp): stash apply / pop / drop and tag push task bodies.
# toolbar_logic.cpp (tb_net_opts) comes with cmake/tests_toolbar.cmake. Deferred: lw-gh-tests is defined after the
# cmake/*.cmake includes.
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL target_sources lw-gh-tests PRIVATE ${CMAKE_SOURCE_DIR}/src/app/nav_logic.cpp)
