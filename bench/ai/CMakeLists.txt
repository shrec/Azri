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
target_compile_definitions(azri_ai_bench PRIVATE AZRI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# Every gate over the tracked corpus; `0 projects, 0 tasks valid` until the data
# cards land. Without Python it still runs and fails with `python3 not found`.
add_test(NAME azri_ai_validate
  COMMAND azri_ai_bench validate --root "${PROJECT_SOURCE_DIR}/bench/ai")
