# Writes the generated azri/version.hpp. Run on every build (`cmake -P`), so the
# string names the commit the binary was built from, not the one configured.
#
# Inputs: -DAZRI_SOURCE_DIR -DAZRI_PROJECT_VERSION -DAZRI_VERSION_TEMPLATE
#         -DAZRI_VERSION_OUTPUT
# String: <project version>+<first 12 hex of HEAD>[.dirty], or
#         <project version>+unknown without git or without a repository.
# file(CONFIGURE) leaves the output untouched when its text is unchanged, so an
# unchanged tree recompiles nothing.

set(_commit "unknown")
find_program(_git git)
if(_git)
  execute_process(
    COMMAND "${_git}" -C "${AZRI_SOURCE_DIR}" rev-parse HEAD
    RESULT_VARIABLE _head_result
    OUTPUT_VARIABLE _head
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(_head_result EQUAL 0 AND _head MATCHES "^[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]")
    string(SUBSTRING "${_head}" 0 12 _commit)
    # Tracked files only: untracked files (build outputs) never make it dirty.
    # --no-optional-locks: a build never takes .git/index.lock or rewrites the index.
    execute_process(
      COMMAND "${_git}" --no-optional-locks -C "${AZRI_SOURCE_DIR}" status --porcelain --untracked-files=no
      RESULT_VARIABLE _status_result
      OUTPUT_VARIABLE _status
      ERROR_QUIET)
    if(NOT _status_result EQUAL 0)
      set(_commit "unknown")
    elseif(NOT "${_status}" STREQUAL "")
      string(APPEND _commit ".dirty")
    endif()
  endif()
endif()

set(AZRI_VERSION_STRING "${AZRI_PROJECT_VERSION}+${_commit}")
file(READ "${AZRI_VERSION_TEMPLATE}" _template)
file(CONFIGURE OUTPUT "${AZRI_VERSION_OUTPUT}" CONTENT "${_template}" @ONLY)
