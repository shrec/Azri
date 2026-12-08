# ctest azri_ai_run_harness_usage: `azri_ai_bench run` takes exactly one of
# --claude and --opencode; both or neither is a usage error, exit 2, before any
# corpus is read. An opencode model must be `provider/model`, and --opencode needs
# --models. (The cases are cmake -P because ctest alone cannot check an exit code
# together with a message.)
#
#   cmake -DBENCH=<azri_ai_bench> -P usage.cmake

if(NOT DEFINED BENCH)
  message(FATAL_ERROR "usage.cmake: -DBENCH=... is required")
endif()

function(expect_usage_error pattern)
  execute_process(
    COMMAND "${BENCH}" run ${ARGN}
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
    RESULT_VARIABLE result
    TIMEOUT 60)
  if(NOT result STREQUAL "2")
    message(FATAL_ERROR "run ${ARGN} ended with '${result}' instead of 2\nstderr:\n${stderr}")
  endif()
  if(NOT stderr MATCHES "${pattern}")
    message(FATAL_ERROR "run ${ARGN}: stderr does not match '${pattern}':\n${stderr}")
  endif()
endfunction()

expect_usage_error("not both"
  --label check --claude none --opencode none --models a/b)
expect_usage_error("missing --claude or --opencode"
  --label check --models a/b)
expect_usage_error("needs --models"
  --label check --opencode none)
expect_usage_error("is not an opencode id provider/model"
  --label check --opencode none --models plain)
expect_usage_error("is not an opencode id provider/model"
  --label check --opencode none --models a/../b)
