# `lw-gh-cli bench` (src/cli/cmd_bench.cpp) times the GUI's snapshot builder and history pages: compile their
# ImGui-free parts into the CLI commands library too.
target_sources(lw_cli_cmds PRIVATE ${CMAKE_SOURCE_DIR}/src/app/repo_logic.cpp ${CMAKE_SOURCE_DIR}/src/app/history_logic.cpp)
