# ctest azri_ai_run_fake_reference: `azri_ai_bench run --reference <file>` with
# azri_ai_fake_claude in place of claude on the fixture task green-reverse.
#
# - `--reference Docs/reference/azri-mvp.md --arms azri-text,azri-compact`: the reference of
#   azri-text is the given file and the reference of azri-compact stays azri-compact.md, so
#   each record's reference_bytes is the size of its own file (CR bytes not counted).
# - An unreadable --reference file is a usage error (exit 2) that names the file, before any
#   run: runs.jsonl is not even created. So is an empty --reference value.
# - --reference is read only when an arm that uses it is scheduled: with `--arms azri-compact`
#   an unreadable file is not an error.
#
#   cmake -DBENCH=<azri_ai_bench> -DFAKE=<azri_ai_fake_claude> -DREFERENCE_DIR=<Docs/reference>
#         -DFIXTURES=<tests/ai_fixtures> -DOUT=<dir under the build tree> -P run_fake_reference.cmake

foreach(variable BENCH FAKE FIXTURES REFERENCE_DIR OUT)
  if(NOT DEFINED ${variable})
    message(FATAL_ERROR "run_fake_reference.cmake: -D${variable}=... is required")
  endif()
endforeach()

function(fail reason)
  file(REMOVE_RECURSE "${OUT}")
  message(FATAL_ERROR "${reason}")
endfunction()

# The size of a reference as `run` reads it: each CRLF is one LF.
function(reference_size path variable)
  file(READ "${path}" text)
  string(REPLACE "\r\n" "\n" text "${text}")
  string(LENGTH "${text}" size)
  set(${variable} "${size}" PARENT_SCOPE)
endfunction()

# A record left by an earlier run would be resumed (skipped): start clean.
file(REMOVE_RECURSE "${OUT}")
set(ENV{AZRI_AI_FAKE_DIR} "${FIXTURES}/fake")

# Runs `run` with the common options and the extra ones; sets stdout, stderr and result.
function(invoke name)
  execute_process(
    COMMAND "${BENCH}" run --label fake --claude "${FAKE}" --root "${FIXTURES}"
      --models claude-sonnet-5-5 --tasks green-reverse
      --results "${OUT}/${name}/runs.jsonl" --transcripts "${OUT}/${name}/transcripts"
      --work "${OUT}/${name}/work" ${ARGN}
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
    RESULT_VARIABLE result
    TIMEOUT 120)
  set(stdout "${stdout}" PARENT_SCOPE)
  set(stderr "${stderr}" PARENT_SCOPE)
  set(result "${result}" PARENT_SCOPE)
endfunction()

# The reference_bytes of the record of `arm` in the record lines `lines` (a text).
function(reference_bytes_of lines arm variable)
  set(rest "${lines}")
  while(NOT rest STREQUAL "")
    string(FIND "${rest}" "\n" newline)
    if(newline EQUAL -1)
      set(line "${rest}")
      set(rest "")
    else()
      string(SUBSTRING "${rest}" 0 ${newline} line)
      math(EXPR after "${newline} + 1")
      string(SUBSTRING "${rest}" ${after} -1 rest)
    endif()
    if(line STREQUAL "")
      continue()
    endif()
    string(JSON line_arm GET "${line}" arm)
    if(line_arm STREQUAL "${arm}")
      string(JSON bytes GET "${line}" reference_bytes)
      set(${variable} "${bytes}" PARENT_SCOPE)
      return()
    endif()
  endwhile()
  fail("no record of the arm ${arm} in:\n${lines}")
endfunction()

reference_size("${REFERENCE_DIR}/azri-compact.md" compact_size)
reference_size("${REFERENCE_DIR}/azri-mvp.md" full_size)
if(compact_size EQUAL full_size)
  fail("azri-compact.md and azri-mvp.md have the same size ${full_size}: the test cannot tell them apart")
endif()

# --reference replaces the reference of azri-text and never that of azri-compact.
invoke(override --reference "${REFERENCE_DIR}/azri-mvp.md" --arms azri-text,azri-compact)
if(NOT result STREQUAL "0")
  fail("run --reference ended with '${result}' instead of 0\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
file(READ "${OUT}/override/runs.jsonl" records)
reference_bytes_of("${records}" azri-text text_bytes)
reference_bytes_of("${records}" azri-compact compact_bytes)
if(NOT text_bytes STREQUAL "${full_size}")
  fail("azri-text reference_bytes is ${text_bytes}, expected ${full_size} (azri-mvp.md):\n${records}")
endif()
if(NOT compact_bytes STREQUAL "${compact_size}")
  fail("azri-compact reference_bytes is ${compact_bytes}, expected ${compact_size} (azri-compact.md):\n${records}")
endif()

# An unreadable file is a usage error that names it, before any run.
invoke(unreadable --reference no-such-reference.md --arms azri-text)
if(NOT result STREQUAL "2")
  fail("run with an unreadable --reference ended with '${result}' instead of 2\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
if(NOT stderr MATCHES "cannot read no-such-reference\\.md, the reference of")
  fail("the usage error does not name the file:\n${stderr}")
endif()
if(EXISTS "${OUT}/unreadable/runs.jsonl")
  fail("a run started although the reference could not be read")
endif()

# An empty value is a usage error like the other options.
execute_process(
  COMMAND "${BENCH}" run --label fake --claude "${FAKE}" --root "${FIXTURES}"
    --models claude-sonnet-5-5 --tasks green-reverse
    --results "${OUT}/empty/runs.jsonl" --transcripts "${OUT}/empty/transcripts"
    --work "${OUT}/empty/work" --reference ""
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
  RESULT_VARIABLE result
  TIMEOUT 120)
if(NOT result STREQUAL "2")
  fail("run with an empty --reference ended with '${result}' instead of 2\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
if(NOT stderr MATCHES "--reference needs a file name")
  fail("the usage error does not name the option:\n${stderr}")
endif()
if(EXISTS "${OUT}/empty/runs.jsonl")
  fail("a run started with an empty --reference")
endif()

# azri-compact does not use --reference, so an unreadable file is not read for it.
invoke(compact_only --reference no-such-reference.md --arms azri-compact)
if(NOT result STREQUAL "0")
  fail("run --arms azri-compact with an unused --reference ended with '${result}' instead of 0\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
file(READ "${OUT}/compact_only/runs.jsonl" records)
reference_bytes_of("${records}" azri-compact compact_bytes)
if(NOT compact_bytes STREQUAL "${compact_size}")
  fail("azri-compact reference_bytes is ${compact_bytes}, expected ${compact_size}:\n${records}")
endif()

file(REMOVE_RECURSE "${OUT}")
