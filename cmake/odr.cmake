# tests/test_odr.cpp scans src/ and tests/ for type names defined in more than one file (ODR violations the linker
# merges silently). lw-gh-tests is defined after this file is included, so the definition is deferred.
cmake_language(DEFER CALL target_compile_definitions lw-gh-tests PRIVATE LW_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
