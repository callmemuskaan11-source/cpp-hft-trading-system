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

foreach(test_target IN ITEMS test_threaded_pipeline test_threaded_failure_scenarios)
    add_executable(${test_target} ${test_target}.cpp)
    target_include_directories(${test_target} PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
    target_link_libraries(${test_target} PRIVATE hft_pipeline hft_warnings)
    add_test(NAME ${test_target} COMMAND ${test_target})
    set_tests_properties(${test_target} PROPERTIES TIMEOUT 180)
endforeach()

add_test(NAME test_spsc_pipeline COMMAND test_threaded_pipeline spsc)
add_test(NAME test_spsc_failure_scenarios COMMAND test_threaded_failure_scenarios spsc)
set_tests_properties(test_spsc_pipeline test_spsc_failure_scenarios PROPERTIES TIMEOUT 180)
