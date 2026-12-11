# ctest azri_ai_run_fake (Docs/plans/2026-12-07-azri-p3.md, card P3-02): runs
# `azri_ai_bench run` with azri_ai_fake_claude in place of claude on the fixture
# task green-reverse (arm azri-text, one model). Round 1 copies
# tests/ai_fixtures/fake/round1/main.azr, which repeats the first argument and so
# fails the hidden case `three`; round 2 copies the right program. The record
# must say first_pass false, green true, repair_rounds 1 and tokens_total 130
# (2 rounds x (10 + 20 + 30 input + 5 output)). OUT is removed before and after.
#
#   cmake -DBENCH=<azri_ai_bench> -DFAKE=<azri_ai_fake_claude> -DREFERENCE_DIR=<Docs/reference>
#         -DFIXTURES=<tests/ai_fixtures> -DOUT=<dir under the build tree> -P run_fake.cmake
#
# Run without --reference, the AZRI arms load Docs/reference/azri-compact.md (the default
# since compact-1); run_fake_reference.cmake covers --reference.

foreach(variable BENCH FAKE FIXTURES REFERENCE_DIR OUT)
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
# The fake writes the first message of the run here (the workspace is removed after the run).
set(ENV{AZRI_AI_FAKE_FIRST_MESSAGE} "${OUT}/first_message.jsonl")
# -DARM=<arm> picks the arm under test: azri-text by default, azri-skel, azri-compact or
# azri-inferred for an opt-in arm (`--arms <arm>` must run that arm and no other).
if(NOT DEFINED ARM)
  set(ARM azri-text)
endif()
# AZRI_INFER is the bench's to set per child, never the caller's: this script's own environment,
# which the bench inherits, has none. The model (the fake) then sees AZRI_INFER=on for
# azri-inferred and no AZRI_INFER for every other arm, and exits 1 (the run ends as an error)
# when it sees otherwise.
unset(ENV{AZRI_INFER})
if(ARM STREQUAL "azri-inferred")
  set(ENV{AZRI_AI_FAKE_EXPECT_INFER} on)
else()
  set(ENV{AZRI_AI_FAKE_EXPECT_INFER} absent)
endif()
set(key "claude-sonnet-5-5/${ARM}/green-reverse")
set(key_dir "claude-sonnet-5-5_${ARM}_green-reverse")

execute_process(
  COMMAND "${BENCH}" run --label fake --claude "${FAKE}" --root "${FIXTURES}"
    --models claude-sonnet-5-5 --arms ${ARM} --tasks green-reverse
    --results "${OUT}/runs.jsonl" --transcripts "${OUT}/transcripts" --work "${OUT}/work"
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
  RESULT_VARIABLE result
  TIMEOUT 120)
if(NOT result STREQUAL "0")
  fail("run ended with '${result}' instead of 0\nstdout:\n${stdout}\nstderr:\n${stderr}")
endif()
if(NOT stdout MATCHES "^1 ${key} ok first_pass=false green=true rounds=1 tokens=130 [0-9]+\\.[0-9]s\r?\n$")
  fail("unexpected progress line:\n${stdout}\nstderr:\n${stderr}")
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
expect("${ARM}" arm)
expect(ok status)
# Every AZRI arm (azri-text, azri-skel, azri-compact, azri-inferred) loads a reference. Without
# --reference that is Docs/reference/azri-compact.md for all of them but azri-inferred, which
# loads its variant azri-compact-inferred.md: reference_bytes is its size without CR bytes, and
# the first message carries that text, not azri-mvp.md.
if(ARM STREQUAL "azri-inferred")
  set(reference_file azri-compact-inferred.md)
  set(reference_heading "# AZRI compact reference, inferred variant")
else()
  set(reference_file azri-compact.md)
  set(reference_heading "# AZRI compact reference")
endif()
file(READ "${REFERENCE_DIR}/${reference_file}" compact)
string(REPLACE "\r\n" "\n" compact "${compact}")
string(LENGTH "${compact}" compact_size)
file(READ "${REFERENCE_DIR}/azri-mvp.md" full)
string(REPLACE "\r\n" "\n" full "${full}")
string(LENGTH "${full}" full_size)
string(JSON reference_type ERROR_VARIABLE reference_error TYPE "${record}" reference_bytes)
if(reference_error OR NOT reference_type STREQUAL "NUMBER")
  fail("reference_bytes is '${reference_type}', expected NUMBER (${reference_error}):\n${record}")
endif()
expect("${compact_size}" reference_bytes)

# The first stdin line is JSON: a newline is the two characters \n in it. The reference
# part is between BEGIN REFERENCE and END REFERENCE; the text of the compact reference
# starts with its heading, the full one with another.
file(READ "${OUT}/first_message.jsonl" first_message)
string(LENGTH "${first_message}" first_message_size)
string(FIND "${first_message}" "BEGIN REFERENCE\\n${reference_heading}\\n" compact_at)
string(FIND "${first_message}" "# AZRI MVP Language Reference" full_at)
if(compact_at EQUAL -1 OR NOT full_at EQUAL -1)
  fail("the first message must carry the compact reference and not the full one (compact at ${compact_at}, full at ${full_at})")
endif()
if(ARM STREQUAL "azri-inferred")
  # The variant replaces the compact reference: azri-compact's text is not in the message.
  string(FIND "${first_message}" "BEGIN REFERENCE\\n# AZRI compact reference\\n" plain_at)
  if(NOT plain_at EQUAL -1)
    fail("the first message of azri-inferred carries the plain compact reference (at ${plain_at})")
  endif()
endif()
if(first_message_size LESS compact_size OR NOT first_message_size LESS full_size)
  fail("the first message has ${first_message_size} bytes; the compact reference has ${compact_size} and the full one ${full_size}")
endif()
expect(OFF first_pass)
expect(ON first_build_ok)
expect(ON green)
expect(1 repair_rounds)
expect(120 tokens_input)
expect(10 tokens_output)
expect(130 tokens_total)
expect(2 rounds 1 round)
expect(ON rounds 0 build_ok)
expect(three rounds 0 failed 0)
expect(3 rounds 1 passed)
string(JSON round_count LENGTH "${record}" rounds)
string(JSON failed_count LENGTH "${record}" rounds 0 failed)
if(NOT round_count EQUAL 2 OR NOT failed_count EQUAL 1)
  fail("expected 2 rounds and 1 failing case in round 1:\n${record}")
endif()

# Every stdout line of the fake (one result per round) is in the transcript,
# and the workspace is gone after the run (no --keep).
file(READ "${OUT}/transcripts/${key_dir}.jsonl" transcript)
string(REGEX MATCHALL "\"type\":\"result\"" results "${transcript}")
list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
  fail("expected 2 result events in the transcript, got ${result_count}:\n${transcript}")
endif()
if(EXISTS "${OUT}/work/${key_dir}" OR EXISTS "${OUT}/work/${key_dir}.eval")
  fail("the workspace of ${key} was not removed")
endif()

file(REMOVE_RECURSE "${OUT}")
