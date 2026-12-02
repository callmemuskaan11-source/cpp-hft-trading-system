add_library(hft_pipeline
    src/strategy_engine.cpp
    src/risk_manager.cpp
    src/order_manager.cpp
    src/execution_gateway.cpp
    src/position_tracker.cpp
    src/event_loop.cpp
    src/threaded_pipeline.cpp
)
target_include_directories(hft_pipeline PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(hft_pipeline PUBLIC hft_market_data PRIVATE hft_warnings Threads::Threads)

add_executable(test_strategy_engine tests/test_strategy.cpp)
target_include_directories(test_strategy_engine PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
target_link_libraries(test_strategy_engine PRIVATE hft_pipeline hft_warnings)
add_test(NAME test_strategy_engine COMMAND test_strategy_engine)

add_executable(test_risk tests/test_risk.cpp)
target_include_directories(test_risk PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
target_link_libraries(test_risk PRIVATE hft_pipeline hft_warnings)
add_test(NAME test_risk COMMAND test_risk)

foreach(test_target IN ITEMS test_oms test_execution test_position_tracker)
    add_executable(${test_target} tests/${test_target}.cpp)
    target_include_directories(${test_target} PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
    target_link_libraries(${test_target} PRIVATE hft_pipeline hft_warnings)
    add_test(NAME ${test_target} COMMAND ${test_target})
endforeach()

target_sources(test_oms PRIVATE ${PROJECT_SOURCE_DIR}/market-data-feed-handler/tests/allocation_failure.cpp)
target_include_directories(test_oms PRIVATE ${PROJECT_SOURCE_DIR}/market-data-feed-handler/tests)

add_executable(trading_sim src/main.cpp)
target_link_libraries(trading_sim PRIVATE hft_pipeline hft_warnings)

add_executable(test_bounded_queue tests/test_bounded_queue.cpp)
target_include_directories(test_bounded_queue PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
target_link_libraries(test_bounded_queue PRIVATE hft_pipeline hft_warnings Threads::Threads)
add_test(NAME test_bounded_queue COMMAND test_bounded_queue)
set_tests_properties(test_bounded_queue PROPERTIES TIMEOUT 30)

add_executable(test_spsc_ring_buffer tests/test_spsc.cpp)
add_executable(test_spsc_stress tests/test_spsc_stress.cpp)
foreach(test_target IN ITEMS test_spsc_ring_buffer test_spsc_stress)
    target_include_directories(${test_target} PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
    target_link_libraries(${test_target} PRIVATE hft_pipeline hft_warnings Threads::Threads)
    add_test(NAME ${test_target} COMMAND ${test_target})
    set_tests_properties(${test_target} PROPERTIES TIMEOUT 180)
endforeach()
