# ctest azri_ai_run_fake_opencode (Docs/measurements/2026-12-07-p3.md, section
# "opencode driver"): runs `azri_ai_bench run --opencode` with
# azri_ai_fake_opencode in place of opencode on the fixture task green-reverse
# (arm azri-text, model opencode-go/glm-5.3). Round 1 copies
# tests/ai_fixtures/fake/round1/main.azr, which fails the hidden case `three`;
# round 2 copies the right program. The fake itself refuses (exit 1) a wrong argv,
# a positional message, a missing --session in round 2, a workspace without .git
# or opencode.json, and an XDG_CONFIG_HOME that is not an empty opencode-config
# directory; the run would then not be green. The record must say first_pass
# false, green true, repair_rounds 1 and, per round, the DELTA of the cumulative
# exports of the fake (round 1: input 9610, cache_creation 2000, cache_read 35776,
# output 421 + 1006; round 2: 142, 500, 12608, 3 + 23). Needs `git` on PATH
# (`git init -q` in the workspace). OUT is removed before and after.
#
#   cmake -DBENCH=<azri_ai_bench> -DFAKE=<azri_ai_fake_opencode>
#         -DFIXTURES=<tests/ai_fixtures> -DOUT=<dir under the build tree> -P run_fake.cmake

foreach(variable BENCH FAKE FIXTURES OUT)
  if(NOT DEFINED ${variable})
    message(FATAL_ERROR "run_fake.cmake: -D${variable}=... is required")
  endif()
endforeach()

function(fail reason)
  file(REMOVE_RECURSE "${OUT}")
  message(FATAL_ERROR "${reason}")
endfunction()

# A record left by an earlier run would be resumed (skipped): start clean.
file(REMOVE_RECURSE "${OUT}")
set(ENV{AZRI_AI_FAKE_DIR} "${FIXTURES}/fake")
set(key "opencode-go/glm-5.3/azri-text/green-reverse")
set(key_dir "opencode-go_glm-5.3_azri-text_green-reverse")

execute_process(
  COMMAND "${BENCH}" run --label fake-opencode --opencode "${FAKE}" --root "${FIXTURES}"
    --models opencode-go/glm-5.3 --arms azri-text --tasks green-reverse
    --results "${OUT}/runs.jsonl" --transcripts "${OUT}/transcripts" --work "${OUT}/work"
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
  RESULT_VARIABLE result
  TIMEOUT 120)
if(NOT result STREQUAL "0")
  fail("run ended with '${result}' instead of 0\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
if(NOT stdout MATCHES "^1 ${key} ok first_pass=false green=true rounds=1 tokens=62089 [0-9]+\\.[0-9]s\r?\n$")
  file(READ "${OUT}/runs.jsonl" failed_record)
  fail("unexpected progress line:\n${stdout}\nstderr:\n${stderr}\nrecord:\n${failed_record}")
endif()

file(READ "${OUT}/runs.jsonl" record)
string(REGEX MATCHALL "\n" newlines "${record}")
list(LENGTH newlines line_count)
if(NOT line_count EQUAL 1)
  fail("expected one record line, got ${line_count}:\n${record}")
endif()

function(expect expected)
  string(JSON actual ERROR_VARIABLE json_error GET "${record}" ${ARGN})
  if(json_error OR NOT actual STREQUAL "${expected}")
    fail("record field '${ARGN}' is '${actual}', expected '${expected}' (${json_error}):\n${record}")
  endif()
endfunction()

expect("${key}" key)
expect(ok status)
expect(OFF first_pass)
expect(ON first_build_ok)
expect(ON green)
expect(1 repair_rounds)
expect(60636 tokens_input)
expect(1453 tokens_output)
expect(62089 tokens_total)
# Round tokens are the deltas of the cumulative exports, not the exports.
expect(9610 rounds 0 input)
expect(2000 rounds 0 cache_creation)
expect(35776 rounds 0 cache_read)
expect(1427 rounds 0 output)
expect(2 rounds 0 turns)
expect(1 rounds 0 self_tests)
expect(1 rounds 0 denials)
expect(142 rounds 1 input)
expect(500 rounds 1 cache_creation)
expect(12608 rounds 1 cache_read)
expect(26 rounds 1 output)
expect(1 rounds 1 turns)
expect(1 rounds 1 self_tests)
expect(0 rounds 1 denials)
expect(2 rounds 1 round)
expect(ON rounds 0 build_ok)
expect(three rounds 0 failed 0)
expect(3 rounds 1 passed)
# AZ-codes of tool_use outputs count; the model's own text does not.
expect(1 diagnostics AZ-E0301)
expect(1 diagnostics AZ-W0001)
string(JSON round_count LENGTH "${record}" rounds)
string(JSON failed_count LENGTH "${record}" rounds 0 failed)
string(JSON diagnostic_count LENGTH "${record}" diagnostics)
if(NOT round_count EQUAL 2 OR NOT failed_count EQUAL 1 OR NOT diagnostic_count EQUAL 2)
  fail("expected 2 rounds, 1 failing case in round 1 and 2 diagnostic codes:\n${record}")
endif()

# Every stdout line of the fake (3 step_start lines over the 2 rounds) is in the
# transcript, the workspace is gone after the run (no --keep), and the empty
# XDG_CONFIG_HOME directory is left under --work.
file(READ "${OUT}/transcripts/${key_dir}.jsonl" transcript)
string(REGEX MATCHALL "\"type\":\"step_start\"" steps "${transcript}")
list(LENGTH steps step_count)
if(NOT step_count EQUAL 3 OR NOT transcript MATCHES "AZ-E9999")
  fail("expected the 3 step_start lines and the text line in the transcript:\n${transcript}")
endif()
if(EXISTS "${OUT}/work/${key_dir}" OR EXISTS "${OUT}/work/${key_dir}.eval")
  fail("the workspace of ${key} was not removed")
endif()
if(NOT IS_DIRECTORY "${OUT}/work/opencode-config")
  fail("${OUT}/work/opencode-config was not created")
endif()

file(REMOVE_RECURSE "${OUT}")
