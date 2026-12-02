foreach(test_target IN ITEMS test_end_to_end test_failure_scenarios)
    add_executable(${test_target} ${test_target}.cpp)
    target_include_directories(${test_target} PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
    target_link_libraries(${test_target} PRIVATE hft_pipeline hft_warnings)
    add_test(NAME ${test_target} COMMAND ${test_target})
endforeach()

target_sources(test_failure_scenarios PRIVATE
    ${PROJECT_SOURCE_DIR}/market-data-feed-handler/tests/allocation_failure.cpp)
target_include_directories(test_failure_scenarios PRIVATE
    ${PROJECT_SOURCE_DIR}/market-data-feed-handler/tests)

add_test(NAME test_zero_sample_measurement
    COMMAND ${CMAKE_COMMAND}
        -DTRADING_SIM=$<TARGET_FILE:trading_sim>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_zero_sample_measurement.cmake)
