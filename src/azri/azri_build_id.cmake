# Writes the generated azri/build_id.hpp, the identity of this build for the module
# graph cache (src/azri/graph_cache.hpp). Run on every build (`cmake -P`).
#
# Inputs: -DAZRI_SOURCE_DIR -DAZRI_BUILD_SALT -DAZRI_VERSION_HEADER
#         -DAZRI_BUILD_ID_OUTPUT
# The id is the first 16 hex of the SHA-256 of the salt (system, compiler, build
# type), the version header and every file under src/azri that is compiled or
# included, so two builds that differ in any of them never share a cache.
# file(CONFIGURE) leaves the output untouched when its text is unchanged, so an
# unchanged tree recompiles nothing.

file(GLOB_RECURSE _inputs
  "${AZRI_SOURCE_DIR}/src/azri/*.cpp"
  "${AZRI_SOURCE_DIR}/src/azri/*.hpp"
  "${AZRI_SOURCE_DIR}/src/azri/*.in")
list(SORT _inputs)
set(_digest "${AZRI_BUILD_SALT}")
foreach(_file IN LISTS _inputs)
  file(SHA256 "${_file}" _file_hash)
  string(APPEND _digest "|${_file_hash}")
endforeach()
if(EXISTS "${AZRI_VERSION_HEADER}")
  file(SHA256 "${AZRI_VERSION_HEADER}" _version_hash)
  string(APPEND _digest "|${_version_hash}")
endif()
string(SHA256 _id "${_digest}")
string(SUBSTRING "${_id}" 0 16 AZRI_BUILD_ID)
file(CONFIGURE OUTPUT "${AZRI_BUILD_ID_OUTPUT}"
  CONTENT "#pragma once\n\n#include <string_view>\n\nnamespace azri {\n\ninline constexpr std::string_view build_id = \"@AZRI_BUILD_ID@\";\n\n}  // namespace azri\n"
  @ONLY)
