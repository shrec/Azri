# azri_bench: edit latency of the Workspace API on a synthetic 10k-line project
# (method: Docs/measurements/2026-12-07-p2a.md).
add_executable(azri_bench azri_bench.cpp)
target_link_libraries(azri_bench PRIVATE azri_core)
target_compile_options(azri_bench PRIVATE ${AZRI_WARNING_OPTIONS})
target_compile_definitions(azri_bench PRIVATE AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# The smoke run only proves every edit commits; its timing is never asserted.
add_test(NAME azri_bench_smoke COMMAND azri_bench --files 2 --edits 5)

# azri_ai_bench: the AI benchmark harness (method: Docs/measurements/2026-12-07-p3.md).
add_subdirectory(ai)
