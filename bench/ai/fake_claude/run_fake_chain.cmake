# ctest azri_ai_run_fake_chain (Docs/plans/2026-12-08-azri-p3-long-horizon.md, card
# LH-2): runs `azri_ai_bench run --chains sum-chain` with azri_ai_fake_claude in
# place of claude, arm azri-text, one model, on the 3-step fixture chain
# tests/ai_fixtures/chain_fixtures/sum-chain. The script builds a corpus under OUT
# (the project `sum`, no tasks, the chain), because the fixture root must not hold a
# `chains/` directory (validate --root tests/ai_fixtures would see it).
#
# AZRI_AI_FAKE_STEPS makes the fake read tests/ai_fixtures/fake_chain/step<k>/
# round<n>/, k being the number of claude processes started in the same workspace,
# so a fresh workspace per step would show as step 1 every time:
#   step 1  round 1 copies nothing (the base program fails); round 2 copies state_1:
#           green after one repair round, 2 x 65 = 130 tokens.
#   step 2  rounds 1-4 copy a program that builds and miscounts: never green, 260
#           tokens, carried_failed = count-two, count-none, count-three.
#   step 3  round 1 copies nothing, so the program it is judged on is the workspace's:
#           state_2 after the reset, which fails exactly count-none. Round 2 copies
#           state_3: green, after_reset true.
# The saved programs must be the programs the steps left (step 2's is the miscounting
# one, not state_2), the workspace must be gone, and a second run must skip the unit.
#
#   cmake -DBENCH=<azri_ai_bench> -DFAKE=<azri_ai_fake_claude>
#         -DFIXTURES=<tests/ai_fixtures> -DOUT=<dir under the build tree> -P run_fake_chain.cmake

cmake_minimum_required(VERSION 3.25)

foreach(variable BENCH FAKE FIXTURES OUT)
  if(NOT DEFINED ${variable})
    message(FATAL_ERROR "run_fake_chain.cmake: -D${variable}=... is required")
  endif()
endforeach()

function(fail reason)
  file(REMOVE_RECURSE "${OUT}")
  message(FATAL_ERROR "${reason}")
endfunction()

# A record left by an earlier run would be resumed (skipped): start clean.
file(REMOVE_RECURSE "${OUT}")
set(corpus "${OUT}/corpus")
file(MAKE_DIRECTORY "${corpus}/tasks" "${corpus}/chains")
file(COPY "${FIXTURES}/projects" DESTINATION "${corpus}")
file(COPY "${FIXTURES}/chain_fixtures/sum-chain" DESTINATION "${corpus}/chains")

set(ENV{AZRI_AI_FAKE_DIR} "${FIXTURES}/fake_chain")
set(ENV{AZRI_AI_FAKE_STEPS} "1")
set(unit "claude-sonnet-5-5/azri-text/sum-chain")
set(unit_dir "claude-sonnet-5-5_azri-text_sum-chain")

function(run_chain)
  execute_process(
    COMMAND "${BENCH}" run --label fake-chain --claude "${FAKE}" --root "${corpus}"
      --models claude-sonnet-5-5 --arms azri-text --chains sum-chain
      --results "${OUT}/runs.jsonl" --transcripts "${OUT}/transcripts" --work "${OUT}/work"
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
    RESULT_VARIABLE result
    TIMEOUT 300)
  if(NOT result STREQUAL "0")
    fail("run ended with '${result}' instead of 0\nstdout:\n${stdout}\nstderr:\n${stderr}")
  endif()
  set(stdout "${stdout}" PARENT_SCOPE)
  set(stderr "${stderr}" PARENT_SCOPE)
endfunction()

run_chain()
# One progress line per step, in step order; the order is the unit's (1).
set(tail "[0-9]+\\.[0-9]s\r?\n")
string(CONCAT pattern
  "^1 ${unit}-1 ok first_pass=false green=true rounds=1 tokens=130 ${tail}"
  "1 ${unit}-2 ok first_pass=false green=false rounds=4 tokens=260 ${tail}"
  "1 ${unit}-3 ok first_pass=false green=true rounds=1 tokens=130 ${tail}$")
if(NOT stdout MATCHES "${pattern}")
  fail("unexpected progress lines:\n${stdout}\nstderr:\n${stderr}")
endif()

# Split runs.jsonl into its lines (not as a CMake list: the records hold brackets).
file(READ "${OUT}/runs.jsonl" text)
set(line_count 0)
while(TRUE)
  string(FIND "${text}" "\n" at)
  if(at LESS 0)
    break()
  endif()
  math(EXPR line_count "${line_count} + 1")
  string(SUBSTRING "${text}" 0 ${at} line)
  set(record_${line_count} "${line}")
  math(EXPR rest "${at} + 1")
  string(SUBSTRING "${text}" ${rest} -1 text)
endwhile()
if(NOT line_count EQUAL 3 OR NOT text STREQUAL "")
  fail("expected 3 record lines, got ${line_count} (rest '${text}')")
endif()

function(expect index expected)
  string(JSON actual ERROR_VARIABLE json_error GET "${record_${index}}" ${ARGN})
  if(json_error OR NOT actual STREQUAL "${expected}")
    fail("record ${index} field '${ARGN}' is '${actual}', expected '${expected}' (${json_error}):\n${record_${index}}")
  endif()
endfunction()

function(expect_length index expected)
  string(JSON actual ERROR_VARIABLE json_error LENGTH "${record_${index}}" ${ARGN})
  if(json_error OR NOT actual EQUAL expected)
    fail("record ${index} length of '${ARGN}' is '${actual}', expected ${expected} (${json_error}):\n${record_${index}}")
  endif()
endfunction()

foreach(step 1 2 3)
  expect(${step} "${unit}-${step}" key)
  expect(${step} "sum-chain-${step}" task)
  expect(${step} brownfield kind)
  expect(${step} azri-text arm)
  expect(${step} ok status)
  expect(${step} sum-chain chain)
  expect(${step} ${step} step)
  expect(${step} OFF first_pass)
  expect(${step} 1 order)
endforeach()

# Step 1: green after one repair round, nothing carried failed, no reset yet.
expect(1 ON green)
expect(1 1 repair_rounds)
expect(1 130 tokens_total)
expect(1 OFF after_reset)
expect_length(1 2 rounds)
expect_length(1 0 carried_failed)

# Step 2: four rounds, never green; the carried cases it breaks, in hidden order.
expect(2 OFF green)
expect(2 4 repair_rounds)
expect(2 260 tokens_total)
expect(2 OFF after_reset)
expect_length(2 4 rounds)
expect_length(2 3 carried_failed)
expect(2 count-two carried_failed 0)
expect(2 count-none carried_failed 1)
expect(2 count-three carried_failed 2)

# Step 3: after the reset to state_2, whose only failing hidden case is count-none.
expect(3 ON green)
expect(3 1 repair_rounds)
expect(3 130 tokens_total)
expect(3 ON after_reset)
expect_length(3 2 rounds)
expect_length(3 1 rounds 0 failed)
expect(3 count-none rounds 0 failed 0)
expect_length(3 0 carried_failed)

# The program as each step left it, before any reset, next to its transcript.
function(expect_saved step fixture)
  set(saved "${OUT}/transcripts/${unit_dir}-${step}.azr")
  if(NOT EXISTS "${saved}")
    fail("the saved program of step ${step} is missing: ${saved}")
  endif()
  file(READ "${saved}" saved_text)
  file(READ "${FIXTURES}/fake_chain/${fixture}/main.azr" fixture_text)
  if(NOT saved_text STREQUAL fixture_text)
    fail("the saved program of step ${step} is not ${fixture}/main.azr")
  endif()
endfunction()
expect_saved(1 step1/round2)
expect_saved(2 step2/round4)
expect_saved(3 step3/round2)
file(READ "${OUT}/transcripts/${unit_dir}-2.azr" step2_program)
if(step2_program MATCHES "command == \"first\"")
  fail("the saved program of step 2 is state_2, not the program the step left")
endif()

# Every stdout line of the fake is in its step's transcript: one result per round.
function(expect_results step results_expected)
  file(READ "${OUT}/transcripts/${unit_dir}-${step}.jsonl" transcript)
  string(REGEX MATCHALL "\"type\":\"result\"" results "${transcript}")
  list(LENGTH results result_count)
  if(NOT result_count EQUAL results_expected)
    fail("expected ${results_expected} result events in the transcript of step ${step}, got ${result_count}")
  endif()
endfunction()
expect_results(1 2)
expect_results(2 4)
expect_results(3 2)

# One workspace per unit, removed at the end (no --keep), and no evaluation directory.
file(GLOB leftovers "${OUT}/work/*")
if(NOT leftovers STREQUAL "")
  fail("the work directory is not empty: ${leftovers}")
endif()

# Resume: every step of the unit is recorded, so a second run runs nothing.
run_chain()
if(NOT stdout STREQUAL "")
  fail("the second run printed:\n${stdout}")
endif()
file(READ "${OUT}/runs.jsonl" again)
string(REGEX MATCHALL "\n" newlines "${again}")
list(LENGTH newlines again_count)
if(NOT again_count EQUAL 3)
  fail("the second run changed runs.jsonl:\n${again}")
endif()

file(REMOVE_RECURSE "${OUT}")
