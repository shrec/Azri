# ctest azri_ai_run_fake_multifile (B1, Docs/measurements/2026-12-07-p3.md, Protocol):
# runs `azri_ai_bench run` with azri_ai_fake_claude on the fixture corpus
# tests/ai_fixtures/multifile, task split-count, arm python. The project `split` is in
# the directory form for python: python/arith.py and python/main.py. Round 1 of the fake
# copies tests/ai_fixtures/fake_multifile/round1/, a main.py that imports arith and the
# new module count, and count.py. So the round passes the hidden cases only when the
# workspace held arith.py (every base file reached the session) and the evaluation
# copied count.py (every program file is the session's result). The record must say
# first_pass true, green true, 65 tokens and program_lines = the lines of arith.py,
# count.py and main.py; the first message must name the files and the entry.
#
#   cmake -DBENCH=<azri_ai_bench> -DFAKE=<azri_ai_fake_claude>
#         -DFIXTURES=<tests/ai_fixtures> -DOUT=<dir under the build tree> -P run_fake_multifile.cmake

foreach(variable BENCH FAKE FIXTURES OUT)
  if(NOT DEFINED ${variable})
    message(FATAL_ERROR "run_fake_multifile.cmake: -D${variable}=... is required")
  endif()
endforeach()

function(fail reason)
  file(REMOVE_RECURSE "${OUT}")
  message(FATAL_ERROR "${reason}")
endfunction()

# A record left by an earlier run would be resumed (skipped): start clean.
file(REMOVE_RECURSE "${OUT}")
set(ENV{AZRI_AI_FAKE_DIR} "${FIXTURES}/fake_multifile")
set(ENV{AZRI_AI_FAKE_FIRST_MESSAGE} "${OUT}/first_message.jsonl")
set(key "claude-sonnet-5-5/python/split-count")
set(key_dir "claude-sonnet-5-5_python_split-count")

execute_process(
  COMMAND "${BENCH}" run --label fake-multifile --claude "${FAKE}" --root "${FIXTURES}/multifile"
    --models claude-sonnet-5-5 --arms python --tasks split-count
    --results "${OUT}/runs.jsonl" --transcripts "${OUT}/transcripts" --work "${OUT}/work"
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
  RESULT_VARIABLE result
  TIMEOUT 120)
if(NOT result STREQUAL "0")
  fail("run ended with '${result}' instead of 0\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
if(NOT stdout MATCHES "^1 ${key} ok first_pass=true green=true rounds=0 tokens=65 [0-9]+\\.[0-9]s\r?\n$")
  fail("unexpected progress line:\n${stdout}\nstderr:\n${stderr}")
endif()

file(READ "${OUT}/runs.jsonl" record)
function(expect expected)
  string(JSON actual ERROR_VARIABLE json_error GET "${record}" ${ARGN})
  if(json_error OR NOT actual STREQUAL "${expected}")
    fail("record field '${ARGN}' is '${actual}', expected '${expected}' (${json_error}):\n${record}")
  endif()
endfunction()

# The lines over every program file of the evaluated workspace: the base arith.py and
# the round's count.py and main.py (a line is an LF; every fixture ends with one).
set(lines 0)
foreach(file "${FIXTURES}/multifile/projects/split/python/arith.py"
             "${FIXTURES}/fake_multifile/round1/count.py"
             "${FIXTURES}/fake_multifile/round1/main.py")
  file(READ "${file}" text)
  string(REGEX MATCHALL "\n" feeds "${text}")
  list(LENGTH feeds count)
  math(EXPR lines "${lines} + ${count}")
endforeach()

expect("${key}" key)
expect(python arm)
expect(ok status)
expect(ON first_pass)
expect(ON green)
expect(0 repair_rounds)
expect(65 tokens_total)
expect(8 rounds 0 passed)
expect("${lines}" program_lines)

# Part 2 of the first message names the program's files and its entry.
file(READ "${OUT}/first_message.jsonl" first_message)
string(FIND "${first_message}"
  "The current directory holds a program in Python 3: the files arith.py, main.py, with main.py as the entry. Every .py file in the directory is part of the program."
  files_at)
if(files_at EQUAL -1)
  fail("the first message does not name the files of the program:\n${first_message}")
endif()

# One result in the transcript, and the workspace and its evaluation copy are gone.
file(READ "${OUT}/transcripts/${key_dir}.jsonl" transcript)
string(REGEX MATCHALL "\"type\":\"result\"" results "${transcript}")
list(LENGTH results result_count)
if(NOT result_count EQUAL 1)
  fail("expected 1 result event in the transcript, got ${result_count}:\n${transcript}")
endif()
if(EXISTS "${OUT}/work/${key_dir}" OR EXISTS "${OUT}/work/${key_dir}.eval")
  fail("the workspace of ${key} was not removed")
endif()

file(REMOVE_RECURSE "${OUT}")
