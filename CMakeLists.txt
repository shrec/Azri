cmake_minimum_required(VERSION 3.25)
project(azri VERSION 0.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Warnings are errors on every supported toolchain.
if(MSVC)
  set(AZRI_WARNING_OPTIONS /W4 /WX /permissive- /utf-8)
else()
  set(AZRI_WARNING_OPTIONS -Wall -Wextra -Wpedantic -Werror)
endif()

configure_file(
  src/azri/version.hpp.in
  "${CMAKE_CURRENT_BINARY_DIR}/generated/azri/version.hpp"
  @ONLY)

add_library(azri_core STATIC src/azri/cli.cpp)
target_include_directories(azri_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(azri_core PUBLIC cxx_std_23)
target_compile_options(azri_core PRIVATE ${AZRI_WARNING_OPTIONS})

add_executable(azri src/azri/main.cpp)
target_link_libraries(azri PRIVATE azri_core)
target_compile_options(azri PRIVATE ${AZRI_WARNING_OPTIONS})

enable_testing()
add_subdirectory(tests)
