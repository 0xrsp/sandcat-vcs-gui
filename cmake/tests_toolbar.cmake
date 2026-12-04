# Workstream H logic without ImGui (tests/test_toolbar_logic.cpp): toolbar / repository / branch / sync task bodies
# and the GitHub logic. Deferred: lw-gh-tests is defined after the cmake/*.cmake includes.
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL target_sources lw-gh-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/app/toolbar_logic.cpp ${CMAKE_SOURCE_DIR}/src/app/github_logic.cpp)
