# homemind_core must stay std-only: it is the part meant to run on a real ESP32.
add_library(homemind_core STATIC
  core/src/reading.cpp
  core/src/isensor.cpp
  core/src/sensor_node.cpp)
target_include_directories(homemind_core PUBLIC core/include)
target_compile_features(homemind_core PUBLIC cxx_std_20)
target_link_libraries(homemind_core PRIVATE homemind_warnings)

add_library(homemind_sim STATIC
  sim/src/time_utils.cpp
  sim/src/outdoor.cpp
  sim/src/physics.cpp
  sim/src/routine.cpp
  sim/src/appliances.cpp
  sim/src/house.cpp)
target_include_directories(homemind_sim PUBLIC sim/include)
target_link_libraries(homemind_sim PUBLIC homemind_core PRIVATE homemind_warnings)

add_library(devices_sim_app STATIC
  app/src/config.cpp
  app/src/mqtt_transport.cpp
  app/src/weather_client.cpp
  app/src/simulator.cpp)
target_include_directories(devices_sim_app PUBLIC app/src)
target_link_libraries(devices_sim_app
  PUBLIC homemind_sim PahoMqttCpp::paho-mqttpp3-static yaml-cpp::yaml-cpp spdlog::spdlog
         nlohmann_json::nlohmann_json CURL::libcurl
  PRIVATE homemind_warnings)

add_executable(devices-sim app/src/main.cpp)
target_link_libraries(devices-sim PRIVATE devices_sim_app homemind_warnings)

if(HOMEMIND_BUILD_TESTS)
  add_executable(devices-sim-tests
    tests/test_reading.cpp
    tests/test_sensor_node.cpp
    tests/test_physics.cpp
    tests/test_time_and_weather.cpp
    tests/test_routine.cpp
    tests/test_house.cpp
    tests/test_config.cpp)
  target_link_libraries(devices-sim-tests PRIVATE devices_sim_app homemind_warnings GTest::gtest_main)
  target_compile_definitions(devices-sim-tests PRIVATE HOMEMIND_CONFIG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/config")
  include(GoogleTest)
  gtest_discover_tests(devices-sim-tests)
endif()
