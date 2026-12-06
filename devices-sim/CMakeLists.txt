# devices-sim: simulated ESP32 sensor nodes.
#
#   homemind_core  PORTABLE (std only): ISensor, ITransport, Reading/JSON, SensorNode, noise.
#   homemind_sim   simulation models + simulated sensors (std only, host side).
#   devices-sim    executable: YAML config, paho MQTT transport, simulated clock, main loop.

add_library(homemind_core STATIC
  core/src/reading.cpp
  core/src/isensor.cpp
  core/src/sensor_node.cpp)
target_include_directories(homemind_core PUBLIC core/include)
target_compile_features(homemind_core PUBLIC cxx_std_20)
target_link_libraries(homemind_core PRIVATE homemind_warnings)

add_library(homemind_sim STATIC
  sim/src/models.cpp
  sim/src/house.cpp)
target_include_directories(homemind_sim PUBLIC sim/include)
target_link_libraries(homemind_sim PUBLIC homemind_core PRIVATE homemind_warnings)

add_executable(devices-sim
  app/src/main.cpp
  app/src/config.cpp
  app/src/mqtt_transport.cpp)
target_link_libraries(devices-sim PRIVATE
  homemind_sim
  homemind_warnings
  PahoMqttCpp::paho-mqttpp3-static
  yaml-cpp::yaml-cpp
  spdlog::spdlog)

if(HOMEMIND_BUILD_TESTS)
  add_executable(devices-sim-tests
    tests/test_reading.cpp
    tests/test_sensor_node.cpp
    tests/test_thermal.cpp
    tests/test_house.cpp)
  target_link_libraries(devices-sim-tests PRIVATE homemind_sim homemind_warnings GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(devices-sim-tests)
endif()
