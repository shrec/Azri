# Runs the real `azri mcp <dir>` with stdin from a file of three requests
# (initialize, tools/list, ping) and checks the stdio transport: exit code 0 at
# EOF, exactly three reply lines in request order, no carriage return in stdout.
# stdout goes to STDOUT_FILE so the checks see the raw bytes the server wrote
# (OUTPUT_VARIABLE could hide a CR); the file is removed at the end.
#
#   cmake -DAZRI=<azri binary> -DREQUESTS=<requests.jsonl> -DWORKSPACE=<dir>
#         -DSTDOUT_FILE=<scratch file under the build tree> -P mcp_stdio.cmake

foreach(variable AZRI REQUESTS WORKSPACE STDOUT_FILE)
  if(NOT DEFINED ${variable})
    message(FATAL_ERROR "mcp_stdio.cmake: -D${variable}=... is required")
  endif()
endforeach()

function(fail reason)
  file(REMOVE "${STDOUT_FILE}")
  message(FATAL_ERROR "${reason}")
endfunction()

execute_process(
  COMMAND "${AZRI}" mcp "${WORKSPACE}"
  INPUT_FILE "${REQUESTS}"
  OUTPUT_FILE "${STDOUT_FILE}"
  ERROR_VARIABLE stderr
  RESULT_VARIABLE result
  TIMEOUT 10)

file(READ "${STDOUT_FILE}" stdout)
if(NOT result STREQUAL "0")
  fail("azri mcp ended with '${result}' instead of 0\nstderr:\n${stderr}")
endif()

# The raw bytes, one list element of two hex digits per byte.
file(READ "${STDOUT_FILE}" hex HEX)
string(REGEX REPLACE "(..)" "\\1;" bytes "${hex}")
string(REGEX REPLACE ";$" "" bytes "${bytes}")
list(LENGTH bytes size)
if(size EQUAL 0)
  fail("azri mcp wrote nothing to stdout\nstderr:\n${stderr}")
endif()
list(FIND bytes "0d" carriage_return)
if(NOT carriage_return EQUAL -1)
  fail("stdout holds a carriage return at byte ${carriage_return}:\n${stdout}")
endif()

# Three lines: three LF bytes, the last byte an LF, and no empty line.
set(newlines ${bytes})
list(FILTER newlines INCLUDE REGEX "^0a$")
list(LENGTH newlines line_count)
if(NOT line_count EQUAL 3)
  fail("expected 3 reply lines, got ${line_count}:\n${stdout}")
endif()
list(GET bytes 0 head)
list(GET bytes -1 tail)
string(FIND ";${bytes};" ";0a;0a;" empty_line)
if(head STREQUAL "0a" OR NOT tail STREQUAL "0a" OR NOT empty_line EQUAL -1)
  fail("every reply must be one non-empty line ending in LF:\n${stdout}")
endif()

# The replies answer requests 1, 2 and 3 in order, starting at byte 0.
set(previous -1)
foreach(expected
    [[{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-11-25","capabilities":{"tools":{}},"serverInfo":{"name":"azri","version":"]]
    [[{"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"read",]]
    [[{"jsonrpc":"2.0","id":3,"result":{}}]])
  string(FIND "${stdout}" "${expected}" at)
  if(at LESS_EQUAL previous OR (previous EQUAL -1 AND NOT at EQUAL 0))
    fail("missing or out of order: ${expected}\nstdout:\n${stdout}")
  endif()
  set(previous ${at})
endforeach()

file(REMOVE "${STDOUT_FILE}")
