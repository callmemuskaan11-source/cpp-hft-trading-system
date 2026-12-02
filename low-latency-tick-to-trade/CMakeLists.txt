add_library(hft_pipeline src/strategy_engine.cpp src/risk_manager.cpp)
target_include_directories(hft_pipeline PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(hft_pipeline PUBLIC hft_market_data PRIVATE hft_warnings)

add_executable(test_strategy_engine tests/test_strategy.cpp)
target_include_directories(test_strategy_engine PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
target_link_libraries(test_strategy_engine PRIVATE hft_pipeline hft_warnings)
add_test(NAME test_strategy_engine COMMAND test_strategy_engine)

add_executable(test_risk tests/test_risk.cpp)
target_include_directories(test_risk PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
target_link_libraries(test_risk PRIVATE hft_pipeline hft_warnings)
add_test(NAME test_risk COMMAND test_risk)
