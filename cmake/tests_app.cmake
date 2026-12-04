# GUI pieces without ImGui that the tests exercise (tests/test_tasks.cpp, tests/test_repo_session.cpp). Deferred:
# lw-gh-tests is defined after the cmake/*.cmake includes.
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL target_sources lw-gh-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/app/tasks.cpp ${CMAKE_SOURCE_DIR}/src/app/repo_logic.cpp)
