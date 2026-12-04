# Changes / conflicts logic without ImGui that tests/test_changes_logic.cpp exercises. Deferred: lw-gh-tests is
# defined after the cmake/*.cmake includes.
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL target_sources lw-gh-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/app/changes_logic.cpp ${CMAKE_SOURCE_DIR}/src/app/conflicts_logic.cpp)
