# azri_ai: the AI benchmark harness (Docs/plans/2026-12-07-azri-p3.md; method:
# Docs/measurements/2026-12-07-p3.md). Every bench/ai/*.cpp except the
# executable's main belongs to the library, globbed (not recursively, so no
# task program is ever compiled) so parallel cards never collide on a list.
file(GLOB AZRI_AI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(FILTER AZRI_AI_SOURCES EXCLUDE REGEX "/azri_ai_bench\\.cpp$")
add_library(azri_ai STATIC ${AZRI_AI_SOURCES})
target_include_directories(azri_ai PUBLIC "${PROJECT_SOURCE_DIR}/bench")
target_link_libraries(azri_ai PUBLIC azri_core)
target_compile_options(azri_ai PRIVATE ${AZRI_WARNING_OPTIONS})

# Python runs the python arm; it is optional at configure time, and without it
# validate fails closed with `python3 not found`.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  set(AZRI_AI_PYTHON "${Python3_EXECUTABLE}")
else()
  set(AZRI_AI_PYTHON "")
endif()

# Compiled-in toolchain defaults (lang.hpp); --azri, --cxx and --python override them.
target_compile_definitions(azri_ai PRIVATE
  AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  AZRI_AI_DEFAULT_AZRI="$<TARGET_FILE:azri>"
  AZRI_AI_DEFAULT_CXX="${CMAKE_CXX_COMPILER}"
  AZRI_AI_DEFAULT_PYTHON="${AZRI_AI_PYTHON}")
# The default azri must exist before anything that links the harness runs.
add_dependencies(azri_ai azri)

add_executable(azri_ai_bench azri_ai_bench.cpp)
target_link_libraries(azri_ai_bench PRIVATE azri_ai)
target_compile_options(azri_ai_bench PRIVATE ${AZRI_WARNING_OPTIONS})
# Its own absolute path goes into each workspace's test.sh (`run`).
target_compile_definitions(azri_ai_bench PRIVATE
  AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  AZRI_AI_BENCH_EXE="$<TARGET_FILE:azri_ai_bench>")

# The task gates (1-6) over the tracked corpus. Without Python it still runs and
# fails with `python3 not found`.
add_test(NAME azri_ai_validate
  COMMAND azri_ai_bench validate --root "${PROJECT_SOURCE_DIR}/bench/ai" --part tasks)

# The chain gates (1 and 7-9) over the tracked corpus: a separate test so each
# stays within AIWorkHub's 300 s per-check limit and ctest can run them side by side.
add_test(NAME azri_ai_validate_chains
  COMMAND azri_ai_bench validate --root "${PROJECT_SOURCE_DIR}/bench/ai" --part chains)

# `validate --part` takes tasks or chains and nothing else (exit 2 with the usage
# text; PASS_REGULAR_EXPRESSION matches the output, it does not check the exit code).
add_test(NAME azri_ai_validate_bad_part
  COMMAND azri_ai_bench validate --part everything)
set_tests_properties(azri_ai_validate_bad_part PROPERTIES
  PASS_REGULAR_EXPRESSION "--part needs tasks or chains[^$]*usage: azri_ai_bench validate")

# A stand-in for the claude CLI (fake_claude/fake_claude.cpp): for its k-th stdin
# message it copies $AZRI_AI_FAKE_DIR/round<k>/* into its cwd and prints one
# fixed `result` event. It is outside the library's (non-recursive) glob.
add_executable(azri_ai_fake_claude fake_claude/fake_claude.cpp)
target_compile_options(azri_ai_fake_claude PRIVATE ${AZRI_WARNING_OPTIONS})

# `run` end to end on the fixture corpus with the fake: round 1 copies a wrong
# program, round 2 the right one. Outputs live under the build directory. Without
# --reference the AZRI arms load Docs/reference/azri-compact.md: the script checks the
# record's reference_bytes and the first message against it (REFERENCE_DIR).
add_test(NAME azri_ai_run_fake
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    "-DFAKE=$<TARGET_FILE:azri_ai_fake_claude>"
    "-DFIXTURES=${PROJECT_SOURCE_DIR}/tests/ai_fixtures"
    "-DREFERENCE_DIR=${PROJECT_SOURCE_DIR}/Docs/reference"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/run_fake"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_claude/run_fake.cmake")

# The same run for the opt-in arm: `--arms azri-skel` runs that arm and only that
# arm (one record, key .../azri-skel/...). Its own OUT: ctest may run tests in parallel.
add_test(NAME azri_ai_run_fake_skel
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    "-DFAKE=$<TARGET_FILE:azri_ai_fake_claude>"
    "-DFIXTURES=${PROJECT_SOURCE_DIR}/tests/ai_fixtures"
    "-DREFERENCE_DIR=${PROJECT_SOURCE_DIR}/Docs/reference"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/run_fake_skel"
    -DARM=azri-skel
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_claude/run_fake.cmake")

# And for azri-compact: `--arms azri-compact` runs that arm and only that arm, and its
# record has reference_bytes (the compact reference is read from Docs/reference).
add_test(NAME azri_ai_run_fake_compact
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    "-DFAKE=$<TARGET_FILE:azri_ai_fake_claude>"
    "-DFIXTURES=${PROJECT_SOURCE_DIR}/tests/ai_fixtures"
    "-DREFERENCE_DIR=${PROJECT_SOURCE_DIR}/Docs/reference"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/run_fake_compact"
    -DARM=azri-compact
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_claude/run_fake.cmake")

# `run --reference <file>`: it replaces the reference of azri-text (azri-mvp.md here) and
# never that of azri-compact; an unreadable or an empty value is a usage error (exit 2).
add_test(NAME azri_ai_run_fake_reference
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    "-DFAKE=$<TARGET_FILE:azri_ai_fake_claude>"
    "-DFIXTURES=${PROJECT_SOURCE_DIR}/tests/ai_fixtures"
    "-DREFERENCE_DIR=${PROJECT_SOURCE_DIR}/Docs/reference"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/run_fake_reference"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_claude/run_fake_reference.cmake")

# `run --chains` end to end on the 3-step fixture chain sum-chain with the fake: one
# workspace for the three steps, a step that never turns green (the next is
# after_reset, judged on state_2), the saved programs, the records and the resume
# skip. The script assembles its corpus under OUT, since tests/ai_fixtures has no chains/.
add_test(NAME azri_ai_run_fake_chain
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    "-DFAKE=$<TARGET_FILE:azri_ai_fake_claude>"
    "-DFIXTURES=${PROJECT_SOURCE_DIR}/tests/ai_fixtures"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/run_fake_chain"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_claude/run_fake_chain.cmake")

# `run` refuses a --models element that is not a plain name: each one becomes
# part of a directory under --work and --transcripts.
add_test(NAME azri_ai_run_bad_model
  COMMAND azri_ai_bench run --label check --claude none --models ../outside)
set_tests_properties(azri_ai_run_bad_model PROPERTIES
  PASS_REGULAR_EXPRESSION "element '[.][.]/outside' is not a plain name")

# A stand-in for the opencode CLI (fake_opencode/fake_opencode.cpp): a new process
# per round, so it keeps its round count in the workspace. It refuses (exit 1) any
# argv, workspace or environment that differs from the opencode driver's protocol.
add_executable(azri_ai_fake_opencode fake_opencode/fake_opencode.cpp)
target_compile_options(azri_ai_fake_opencode PRIVATE ${AZRI_WARNING_OPTIONS})

# `run --opencode` end to end on the fixture corpus with the fake: round 1 copies
# a wrong program, round 2 the right one; round tokens are the export deltas.
# `git` must be on PATH (the driver runs `git init -q` in each workspace).
add_test(NAME azri_ai_run_fake_opencode
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    "-DFAKE=$<TARGET_FILE:azri_ai_fake_opencode>"
    "-DFIXTURES=${PROJECT_SOURCE_DIR}/tests/ai_fixtures"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/run_fake_opencode"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_opencode/run_fake.cmake")

# `run` takes exactly one of --claude and --opencode (exit 2 otherwise).
add_test(NAME azri_ai_run_harness_usage
  COMMAND "${CMAKE_COMMAND}"
    "-DBENCH=$<TARGET_FILE:azri_ai_bench>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/fake_opencode/usage.cmake")
