add_library(gateway_lib STATIC
  src/message.cpp
  src/db_writer.cpp)
target_include_directories(gateway_lib PUBLIC src)
target_link_libraries(gateway_lib
  PUBLIC homemind_core nlohmann_json::nlohmann_json libpqxx::pqxx spdlog::spdlog
  PRIVATE homemind_warnings)

add_executable(gateway src/main.cpp)
target_link_libraries(gateway PRIVATE gateway_lib PahoMqttCpp::paho-mqttpp3-static homemind_warnings)

if(HOMEMIND_BUILD_TESTS)
  add_executable(gateway-tests tests/test_message.cpp tests/test_bounded_queue.cpp)
  target_link_libraries(gateway-tests PRIVATE gateway_lib homemind_warnings GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(gateway-tests)
endif()
