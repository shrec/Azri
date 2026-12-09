# ctest azri_ai_run_fake_call_rule_* (Docs/specs/2026-12-09-azri-regularity.md, section 4,
# card R1-2): `azri_ai_bench run` with azri_ai_fake_claude on the fixture task green-reverse
# for one arm, -DARM=azri-named-all | azri-optional-names | azri-compact. It checks:
#  - the record names the arm, its status is ok, and reference_bytes is the size (without CR
#    bytes) of the arm's own reference: Docs/reference/azri-compact-named-all.md,
#    azri-compact-optional-names.md or azri-compact.md;
#  - the first message carries that text, and (for a variant) not the compact reference;
#  - the model process (the fake) saw AZRI_CALL_RULE equal to the arm's rule, and azri-compact
#    saw none (the script unsets it first, so the bench can run);
#  - the grading children saw the rule too: the fixture programs call `print` positionally,
#    which `azri check` rejects under named-all (round 1 does not build, never green) and
#    accepts under optional-names and the control (round 1 builds, green in round 2).
# OUT is removed before and after.
#
#   cmake -DBENCH=<azri_ai_bench> -DFAKE=<azri_ai_fake_claude> -DREFERENCE_DIR=<Docs/reference>
#         -DFIXTURES=<tests/ai_fixtures> -DOUT=<dir under the build tree> -DARM=<arm>
#         -P run_fake_call_rule.cmake

foreach(variable BENCH FAKE FIXTURES REFERENCE_DIR OUT ARM)
  if(NOT DEFINED ${variable})
    message(FATAL_ERROR "run_fake_call_rule.cmake: -D${variable}=... is required")
  endif()
endforeach()

function(fail reason)
  file(REMOVE_RECURSE "${OUT}")
  message(FATAL_ERROR "${reason}")
endfunction()

# The arm's rule (as the model process must see it), its reference file, and whether the
# fixture programs build under that rule.
if(ARM STREQUAL "azri-named-all")
  set(rule "named-all")
  set(reference_file "azri-compact-named-all.md")
  set(builds OFF)
elseif(ARM STREQUAL "azri-optional-names")
  set(rule "optional-names")
  set(reference_file "azri-compact-optional-names.md")
  set(builds ON)
elseif(ARM STREQUAL "azri-compact")
  set(rule "<unset>")
  set(reference_file "azri-compact.md")
  set(builds ON)
else()
  fail("run_fake_call_rule.cmake: -DARM must be azri-named-all, azri-optional-names or azri-compact, not '${ARM}'")
endif()
set(key "claude-sonnet-5-5/${ARM}/green-reverse")

# A record left by an earlier run would be resumed (skipped): start clean. `run` refuses to
# start with AZRI_CALL_RULE in its own environment, so this script never has it.
file(REMOVE_RECURSE "${OUT}")
unset(ENV{AZRI_CALL_RULE})
set(ENV{AZRI_AI_FAKE_DIR} "${FIXTURES}/fake")
set(ENV{AZRI_AI_FAKE_FIRST_MESSAGE} "${OUT}/first_message.jsonl")
set(ENV{AZRI_AI_FAKE_ENV_FILE} "${OUT}/seen_rule.txt")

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

# The reference of the arm: its size is reference_bytes, and the first message carries it.
file(READ "${REFERENCE_DIR}/${reference_file}" reference)
string(REPLACE "\r\n" "\n" reference "${reference}")
string(LENGTH "${reference}" reference_size)
expect("${reference_size}" reference_bytes)
file(READ "${REFERENCE_DIR}/azri-compact.md" compact)
string(REPLACE "\r\n" "\n" compact "${compact}")
file(READ "${OUT}/first_message.jsonl" first_line)
string(STRIP "${first_line}" first_line)
string(JSON message ERROR_VARIABLE json_error GET "${first_line}" message content)
if(json_error)
  fail("the first message is not a stream-json user line (${json_error}):\n${first_line}")
endif()
string(FIND "${message}" "${reference}" reference_at)
string(FIND "${message}" "${compact}" compact_at)
if(reference_at EQUAL -1)
  fail("the first message does not carry ${reference_file}")
endif()
if(NOT ARM STREQUAL "azri-compact" AND NOT compact_at EQUAL -1)
  fail("the first message of ${ARM} carries the compact reference too; it must carry only ${reference_file}")
endif()

# The model process saw the arm's rule (azri-compact: none).
file(READ "${OUT}/seen_rule.txt" seen)
string(STRIP "${seen}" seen)
if(NOT seen STREQUAL "${rule}")
  fail("the model process saw AZRI_CALL_RULE '${seen}', expected '${rule}'")
endif()

# The grading children saw it too: whether round 1 builds depends on the rule.
expect(${builds} first_build_ok)
expect(${builds} rounds 0 build_ok)
expect(${builds} green)

file(REMOVE_RECURSE "${OUT}")
