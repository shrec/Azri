# azri_startup_bench: the start-up benchmark of D12 (Docs/specs/2026-12-08-azri-modules-m1.md
# §7). It generates a program of 10 modules and about 5,000 lines in AZRI and in
# Python and prints the median time of `azri run` cold, `azri run` warm, `azri run`
# after one private body was edited (partial) and `python main.py` warm. It runs the
# child processes through the harness's process
# runner (bench/ai/process.hpp), never through a shell.
add_executable(azri_startup_bench azri_startup_bench.cpp)
target_link_libraries(azri_startup_bench PRIVATE azri_ai)
target_compile_options(azri_startup_bench PRIVATE ${AZRI_WARNING_OPTIONS})

# The python the benchmark times; without one the python row says so (the tool still
# runs, and --python names one).
find_program(AZRI_STARTUP_PYTHON NAMES python3 python)
if(NOT AZRI_STARTUP_PYTHON)
  set(AZRI_STARTUP_PYTHON "")
endif()
target_compile_definitions(azri_startup_bench PRIVATE
  AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  AZRI_STARTUP_AZRI="$<TARGET_FILE:azri>"
  AZRI_STARTUP_PYTHON="${AZRI_STARTUP_PYTHON}")
add_dependencies(azri_startup_bench azri)

# The smoke run: one run of each, in a scratch directory under the build directory. It
# only proves the tool completes and prints the four rows; no timing is asserted. (The
# parentheses of the partial row are bracket expressions: `[(]` and `[)]`.)
add_test(NAME azri_startup_bench_smoke
  COMMAND azri_startup_bench --runs 1 --work "${CMAKE_CURRENT_BINARY_DIR}/smoke")
set_tests_properties(azri_startup_bench_smoke PROPERTIES
  PASS_REGULAR_EXPRESSION "azri run cold[^$]*azri run warm[^$]*azri run [(]partial, one private body edited[)][^$]*python main.py warm")
