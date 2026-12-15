cmake_minimum_required(VERSION 3.25)
project(azri VERSION 0.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Warnings are errors on every supported toolchain.
set(AZRI_WARNING_OPTIONS -Wall -Wextra -Wpedantic -Werror)

# The version header is regenerated on every build (not at configure time) so it
# names the commit built; it is rewritten only when its text changes.
set(AZRI_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/azri/version.hpp")
add_custom_target(azri_version
  COMMAND "${CMAKE_COMMAND}"
    "-DAZRI_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DAZRI_PROJECT_VERSION=${PROJECT_VERSION}"
    "-DAZRI_VERSION_TEMPLATE=${CMAKE_CURRENT_SOURCE_DIR}/src/azri/version.hpp.in"
    "-DAZRI_VERSION_OUTPUT=${AZRI_VERSION_HEADER}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/azri_version.cmake"
  BYPRODUCTS "${AZRI_VERSION_HEADER}"
  COMMENT "Generating azri/version.hpp"
  VERBATIM)

# The build id keys the module graph cache (src/azri/graph_cache.hpp): one id per
# build, so no other build reads the cache. Like the version header it is regenerated
# on every build and rewritten only when its text changes; it hashes every
# src/azri source, the version header and the toolchain, so any change of the binary
# changes it and an unchanged tree recompiles nothing.
set(AZRI_BUILD_ID_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/azri/build_id.hpp")
add_custom_target(azri_build_id
  COMMAND "${CMAKE_COMMAND}"
    "-DAZRI_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DAZRI_BUILD_SALT=${CMAKE_SYSTEM_NAME} ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} $<CONFIG>"
    "-DAZRI_VERSION_HEADER=${AZRI_VERSION_HEADER}"
    "-DAZRI_BUILD_ID_OUTPUT=${AZRI_BUILD_ID_HEADER}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/src/azri/azri_build_id.cmake"
  BYPRODUCTS "${AZRI_BUILD_ID_HEADER}"
  COMMENT "Generating azri/build_id.hpp"
  VERBATIM)
add_dependencies(azri_build_id azri_version)

# Every src/azri/*.cpp except the thin main belongs to azri_core. Globbing (with
# CONFIGURE_DEPENDS) keeps parallel cards from colliding on one source list.
file(GLOB AZRI_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/azri/*.cpp")
list(FILTER AZRI_CORE_SOURCES EXCLUDE REGEX "/main\\.cpp$")
# Every templates/*.azr is embedded in azri_core (src/azri/skeleton.hpp) by a
# generated source, rewritten whenever a template or the script changes. Adding a
# template file and rebuilding adds a template; azri reads no template file at run time.
set(AZRI_TEMPLATES_CPP "${CMAKE_CURRENT_BINARY_DIR}/generated/azri_templates.cpp")
file(GLOB AZRI_TEMPLATE_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/templates/*.azr")
add_custom_command(
  OUTPUT "${AZRI_TEMPLATES_CPP}"
  COMMAND "${CMAKE_COMMAND}"
    "-DAZRI_TEMPLATES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/templates"
    "-DAZRI_TEMPLATES_OUTPUT=${AZRI_TEMPLATES_CPP}"
    # The file list is part of the command, so removing a template reruns it:
    # ninja reruns a changed command, but not one that only lost a DEPENDS entry.
    "-DAZRI_TEMPLATE_FILES=${AZRI_TEMPLATE_FILES}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/azri_embed_templates.cmake"
  DEPENDS ${AZRI_TEMPLATE_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/azri_embed_templates.cmake"
  COMMENT "Embedding templates/*.azr"
  VERBATIM)
add_library(azri_core STATIC ${AZRI_CORE_SOURCES} "${AZRI_TEMPLATES_CPP}")
target_include_directories(azri_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_BINARY_DIR}/generated")
# Vendored headers (third_party/ultrafast/arith64.hpp, the limb primitives of
# src/azri/wide_int.hpp) are included as "ultrafast/..."; as system headers their
# own diagnostics do not break the build.
target_include_directories(azri_core SYSTEM PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
target_compile_features(azri_core PUBLIC cxx_std_23)
add_dependencies(azri_core azri_version azri_build_id)
target_compile_options(azri_core PRIVATE ${AZRI_WARNING_OPTIONS})

add_executable(azri src/azri/main.cpp)
target_link_libraries(azri PRIVATE azri_core)
target_compile_options(azri PRIVATE ${AZRI_WARNING_OPTIONS})

enable_testing()
add_subdirectory(bench)
add_subdirectory(tests)
