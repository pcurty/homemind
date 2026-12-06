# homemind_core must stay std-only: it is the part meant to run on a real ESP32.
add_library(homemind_core STATIC
  src/reading.cpp
  src/isensor.cpp
  src/sensor_node.cpp)
target_include_directories(homemind_core PUBLIC include)
target_compile_features(homemind_core PUBLIC cxx_std_20)
target_link_libraries(homemind_core PRIVATE homemind_warnings)
