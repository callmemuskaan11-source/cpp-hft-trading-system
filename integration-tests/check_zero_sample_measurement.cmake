execute_process(
    COMMAND "${TRADING_SIM}" --measure --seed 7 --events 100000 --order-quantity 101
    RESULT_VARIABLE exit_code
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error_output)

if(NOT "${exit_code}" STREQUAL "1")
    message(FATAL_ERROR "Expected zero-sample exit status 1, got ${exit_code}\n${output}\n${error_output}")
endif()

string(REGEX MATCHALL "submissions=0 fills=0 samples=0[^\n]*valid=0 latency=unavailable reason=no_successful_submissions" invalid_runs "${output}")
list(LENGTH invalid_runs run_count)
if(NOT run_count EQUAL 3)
    message(FATAL_ERROR "Expected three explicitly invalid zero-sample runs\n${output}\n${error_output}")
endif()
