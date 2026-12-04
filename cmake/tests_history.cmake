# History / compare logic without ImGui (tests/test_history_logic.cpp). Deferred: lw-gh-tests is defined after the
# cmake/*.cmake includes.
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL target_sources lw-gh-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/app/history_logic.cpp)
