# Every tests/*.cpp but ai_suites_test.cpp, ai_suite_run_test.cpp, ai_suite_start_test.cpp and
# ai_probe_test.cpp belongs to azri_tests (globbed so parallel cards never collide on one source
# list). The call-rule experiment's tests are gone (R1-3d); its process-environment tests of the
# runner live in tests/ai_process_test.cpp. ai_suites_test.cpp, ai_suite_run_test.cpp (with
# ai_suite_start_test.cpp) and ai_probe_test.cpp are the executables azri_suites_tests,
# azri_suite_run_tests and azri_probe_tests (below): their own mains skip with SKIP_RETURN_CODE
# when pytest is not importable, which doctest's main cannot do.
file(GLOB AZRI_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(FILTER AZRI_TEST_SOURCES EXCLUDE REGEX "/ai_suites_test\\.cpp$")
list(FILTER AZRI_TEST_SOURCES EXCLUDE REGEX "/ai_suite_run_test\\.cpp$")
list(FILTER AZRI_TEST_SOURCES EXCLUDE REGEX "/ai_suite_start_test\\.cpp$")
list(FILTER AZRI_TEST_SOURCES EXCLUDE REGEX "/ai_probe_test\\.cpp$")
add_executable(azri_tests ${AZRI_TEST_SOURCES})
target_link_libraries(azri_tests PRIVATE azri_core azri_ai)
target_compile_options(azri_tests PRIVATE ${AZRI_WARNING_OPTIONS})
# CMAKE_COMMAND_PATH and AZRI_EXE are the children of the process-runner tests
# (tests/ai_process_test.cpp).
target_compile_definitions(azri_tests PRIVATE
  AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  CMAKE_COMMAND_PATH="${CMAKE_COMMAND}"
  AZRI_EXE="$<TARGET_FILE:azri>")
add_dependencies(azri_tests azri)
# The vendored doctest header is a system include so its own warnings do not break the build.
target_include_directories(azri_tests SYSTEM PRIVATE
  "${PROJECT_SOURCE_DIR}/third_party/doctest")

# doctest's TEST_CASE expands __COUNTER__, which clang >= 21 reports under
# -Wpedantic as a C2y extension; silence only that diagnostic, only where known.
include(CheckCXXCompilerFlag)
check_cxx_compiler_flag(-Wc2y-extensions AZRI_HAS_WC2Y_EXTENSIONS)
if(AZRI_HAS_WC2Y_EXTENSIONS)
  # Must follow AZRI_WARNING_OPTIONS: a later -Wpedantic would re-enable it.
  target_compile_options(azri_tests PRIVATE -Wno-c2y-extensions)
endif()

# azri_suites_tests: the external pytest-judged suites (tests/ai_suites_test.cpp, SCB-1), with
# its own main. When `<python> -c "import pytest"` fails it prints why, runs only the cases
# that need no pytest and exits 77, which ctest reports as skipped (SKIP_RETURN_CODE): it
# never passes silently. The judging cases run pytest seven times and build the fixture's C++
# program twice, once under AddressSanitizer. Its time is not measured yet; it is measured
# at review.
add_executable(azri_suites_tests ai_suites_test.cpp)
target_link_libraries(azri_suites_tests PRIVATE azri_core azri_ai)
target_compile_options(azri_suites_tests PRIVATE ${AZRI_WARNING_OPTIONS})
target_compile_definitions(azri_suites_tests PRIVATE AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(azri_suites_tests SYSTEM PRIVATE
  "${PROJECT_SOURCE_DIR}/third_party/doctest")
if(AZRI_HAS_WC2Y_EXTENSIONS)
  target_compile_options(azri_suites_tests PRIVATE -Wno-c2y-extensions)
endif()
add_test(NAME azri_tests_suites COMMAND azri_suites_tests)
set_tests_properties(azri_tests_suites PROPERTIES SKIP_RETURN_CODE 77)

# azri_probe_tests: `judge --probe` (tests/ai_probe_test.cpp, OWN-3), with the same skipping
# main: without an importable pytest it runs only the cases that need none (classification,
# argv, command line, refusals) and exits 77. Its `probe judge*` cases run pytest five times
# (one fake suite, the azri-objgraph reference on steps 1-3, a python program with one case
# per class, ten seconds of them a timeout) and build one C++ program under
# AddressSanitizer; `probe self-test` runs the probe's selftest.py once. Its time is not
# measured yet; it is measured at review.
add_executable(azri_probe_tests ai_probe_test.cpp)
target_link_libraries(azri_probe_tests PRIVATE azri_core azri_ai)
target_compile_options(azri_probe_tests PRIVATE ${AZRI_WARNING_OPTIONS})
target_compile_definitions(azri_probe_tests PRIVATE AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(azri_probe_tests SYSTEM PRIVATE
  "${PROJECT_SOURCE_DIR}/third_party/doctest")
if(AZRI_HAS_WC2Y_EXTENSIONS)
  target_compile_options(azri_probe_tests PRIVATE -Wno-c2y-extensions)
endif()
add_test(NAME azri_tests_probe COMMAND azri_probe_tests)
set_tests_properties(azri_tests_probe PROPERTIES SKIP_RETURN_CODE 77)

# azri_suite_run_tests: `run --suites` (tests/ai_suite_run_test.cpp, SCB-2), with the same
# skipping main, and start suites (tests/ai_suite_start_test.cpp, OWN-5, no main of its own). It
# starts azri_ai_bench with azri_ai_fake_claude in place of claude, so both are built first and
# their paths are compiled in. Its `suite run*` cases run pytest 22 times: 14 on the
# 2-checkpoint fixture (13 rounds of `run --suites` and one judgement) and 8 on the 3-checkpoint
# start fixture (6 rounds and two judgements); and run.sh once under bash. Its time is not
# measured yet; it is measured at review.
# AZRI_TEST_BASH is the bash of that `bash run.sh` check: on Windows the bash of Git for Windows
# next to git (never System32's WSL launcher, which cannot run a Windows path), elsewhere bash on
# PATH. Not found: it is empty and that check fails with the reason.
# AZRI_TEST_GIT is git on PATH, for the check that a model's workspace is its own repository
# (HARN-2). Not found: it is empty and the test skips that git check with a message.
set(AZRI_TEST_BASH_PATH "")
set(AZRI_TEST_GIT_PATH "")
find_program(AZRI_TEST_GIT git)
if(AZRI_TEST_GIT)
  set(AZRI_TEST_GIT_PATH "${AZRI_TEST_GIT}")
endif()
if(WIN32)
  if(AZRI_TEST_GIT)
    get_filename_component(AZRI_TEST_GIT_DIR "${AZRI_TEST_GIT}" DIRECTORY)
    find_program(AZRI_TEST_BASH bash
      PATHS "${AZRI_TEST_GIT_DIR}/../bin" "${AZRI_TEST_GIT_DIR}/../../bin"
      NO_DEFAULT_PATH)
  endif()
else()
  find_program(AZRI_TEST_BASH bash)
endif()
if(AZRI_TEST_BASH)
  set(AZRI_TEST_BASH_PATH "${AZRI_TEST_BASH}")
endif()
add_executable(azri_suite_run_tests ai_suite_run_test.cpp ai_suite_start_test.cpp)
target_link_libraries(azri_suite_run_tests PRIVATE azri_core azri_ai)
target_compile_options(azri_suite_run_tests PRIVATE ${AZRI_WARNING_OPTIONS})
target_compile_definitions(azri_suite_run_tests PRIVATE
  AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  AZRI_AI_BENCH_EXE="$<TARGET_FILE:azri_ai_bench>"
  AZRI_AI_FAKE_CLAUDE="$<TARGET_FILE:azri_ai_fake_claude>"
  AZRI_TEST_BASH="${AZRI_TEST_BASH_PATH}"
  AZRI_TEST_GIT="${AZRI_TEST_GIT_PATH}")
add_dependencies(azri_suite_run_tests azri_ai_bench azri_ai_fake_claude)
target_include_directories(azri_suite_run_tests SYSTEM PRIVATE
  "${PROJECT_SOURCE_DIR}/third_party/doctest")
if(AZRI_HAS_WC2Y_EXTENSIONS)
  target_compile_options(azri_suite_run_tests PRIVATE -Wno-c2y-extensions)
endif()
add_test(NAME azri_tests_suite_run COMMAND azri_suite_run_tests)
set_tests_properties(azri_tests_suite_run PROPERTIES SKIP_RETURN_CODE 77)

# azri_tests runs in five shards, so `ctest -j` spreads it over cores and no quality
# check reaches AIWorkHub's 300 s limit; each validate shard is its own quality check.
# Measured on 2026-12-08: the whole binary took 264 s alone, and its `validate` cases
# (fixture builds) took about 230 s of that. In the combined-tree accept gate on
# 2026-12-08, azri_tests_validate_1 took 256.9 s and azri_tests_validate_2 184.8 s, and
# azri_tests_validate_3 did not finish within 300 s, because it held the two
# `validate --shard` and scratch cases. azri_tests_validate_4 takes those two (one full
# run and three shard runs over the fixtures, then five small runs, four of them at
# once): 44.6 s alone on a quiet machine (2026-12-08), under its 60 s target.
# Every case runs in exactly one shard: the first excludes `validate*`, `multifile*`,
# `gen-cases*` and `sanitize*`, and the last takes the `validate*` cases the four named
# shards do not.
# azri_tests_multifile takes the `multifile*` cases (B1, the directory form): they build
# the fixture project split of tests/ai_fixtures/multifile in all three languages, so
# they stay out of the shards above, whose times were measured without them. Its time
# is not measured yet; it is measured at review.
# azri_tests_gen_cases takes the `gen-cases*` cases (tests/ai_gen_cases_test.cpp, S2-2c):
# four of them build and run both references of the three steps of the fixture chain
# tests/ai_fixtures/gen_chain, so they stay out of the shards above. Its time is not
# measured yet; it is measured at review.
# azri_tests_sanitize takes the `sanitize*` cases (tests/ai_sanitize_test.cpp, SAN-1): four
# of them build C++ programs with the default toolchain, two under AddressSanitizer or
# UBSan, so they stay out of the shards above. The two `sanitize c*` cases of
# tests/ai_c_arm_test.cpp (HARN-3) build C programs the same way, one under AddressSanitizer.
# Its time is not measured yet; it is measured at review.
add_test(NAME azri_tests COMMAND azri_tests
  "--test-case-exclude=validate*,multifile*,gen-cases*,sanitize*")
add_test(NAME azri_tests_multifile COMMAND azri_tests "--test-case=multifile*")
add_test(NAME azri_tests_gen_cases COMMAND azri_tests "--test-case=gen-cases*")
add_test(NAME azri_tests_sanitize COMMAND azri_tests "--test-case=sanitize*")
add_test(NAME azri_tests_validate_1 COMMAND azri_tests
  "--test-case=validate reports each chain gate failure*")
add_test(NAME azri_tests_validate_2 COMMAND azri_tests
  "--test-case=validate prints the same output*,validate --part*")
add_test(NAME azri_tests_validate_4 COMMAND azri_tests
  "--test-case=validate --shard*,validate runs of different parts*")
add_test(NAME azri_tests_validate_3 COMMAND azri_tests "--test-case=validate*"
  "--test-case-exclude=validate reports each chain gate failure*,validate prints the same output*,validate --part*,validate --shard*,validate runs of different parts*")

add_test(NAME azri_cli_version COMMAND azri --version)
set_tests_properties(azri_cli_version PROPERTIES PASS_REGULAR_EXPRESSION
  "^azri 0\\.0\\.0\\+([0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f](\\.dirty)?|unknown)\n")

# `azri mcp <dir>` over real stdio (Docs/reference/azri-mcp.md): three requests from
# a tracked file, three reply lines, no CR, exit 0 at EOF. The workspace is
# examples/, which initialize, tools/list and ping never write to.
add_test(NAME azri_mcp_stdio
  COMMAND "${CMAKE_COMMAND}"
    "-DAZRI=$<TARGET_FILE:azri>"
    "-DREQUESTS=${CMAKE_CURRENT_SOURCE_DIR}/mcp_stdio_requests.jsonl"
    "-DWORKSPACE=${PROJECT_SOURCE_DIR}/examples"
    "-DSTDOUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/mcp_stdio.out"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/mcp_stdio.cmake")
