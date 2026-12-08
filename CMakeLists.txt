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

# Every src/azri/*.cpp except the thin main belongs to azri_core. Globbing (with
# CONFIGURE_DEPENDS) keeps parallel cards from colliding on one source list.
file(GLOB AZRI_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/azri/*.cpp")
list(FILTER AZRI_CORE_SOURCES EXCLUDE REGEX "/main\\.cpp$")
add_library(azri_core STATIC ${AZRI_CORE_SOURCES})
target_include_directories(azri_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(azri_core PUBLIC cxx_std_23)
add_dependencies(azri_core azri_version)
target_compile_options(azri_core PRIVATE ${AZRI_WARNING_OPTIONS})

add_executable(azri src/azri/main.cpp)
target_link_libraries(azri PRIVATE azri_core)
target_compile_options(azri PRIVATE ${AZRI_WARNING_OPTIONS})

enable_testing()
add_subdirectory(bench)
add_subdirectory(tests)
