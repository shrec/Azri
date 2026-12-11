# azri_bench: edit latency of the Workspace API on a synthetic 10k-line project
# (method: Docs/measurements/2026-12-07-p2a.md).
add_executable(azri_bench azri_bench.cpp)
target_link_libraries(azri_bench PRIVATE azri_core)
target_compile_options(azri_bench PRIVATE ${AZRI_WARNING_OPTIONS})
target_compile_definitions(azri_bench PRIVATE AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# The smoke runs only prove every edit commits; their timing is never asserted.
# The module layout (M1-4) edits f01.azr, which every other file uses, and the
# other files. Both runs share `.scratch/azri_bench`, so they never run at once.
add_test(NAME azri_bench_smoke COMMAND azri_bench --files 2 --edits 5)
add_test(NAME azri_bench_modules_smoke COMMAND azri_bench --files 3 --edits 6 --modules 1)
set_tests_properties(azri_bench_smoke azri_bench_modules_smoke PROPERTIES
  RESOURCE_LOCK azri_bench_scratch)

# azri_ai_bench: the AI benchmark harness (method: Docs/measurements/2026-12-07-p3.md).
add_subdirectory(ai)

# azri_startup_bench: the start-up benchmark of the module graph cache (D12, M1-6). It
# uses the harness's process runner, so it follows azri_ai.
add_subdirectory(startup)
