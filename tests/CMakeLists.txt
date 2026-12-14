find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(msp_tests
  test_bounded_queue.cpp
  test_decoder.cpp
  test_validator.cpp
  test_feature_extractor.cpp
  test_windower.cpp
  test_pipeline.cpp
  test_config.cpp
  test_postgres_storage.cpp)
target_link_libraries(msp_tests PRIVATE msp_core msp_warnings PkgConfig::PQXX GTest::gtest_main)
# Integration test against a real database runs only when MSP_TEST_PG is set.
gtest_discover_tests(msp_tests DISCOVERY_TIMEOUT 30 PROPERTIES TIMEOUT 120)
