# HomeMind — C++ superbuild (IoT side).
#
#   devices-sim/  simulated ESP32-like sensors publishing over MQTT
#   gateway/      MQTT -> TimescaleDB ingestion (phase 3)
#
# Build:  cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
cmake_minimum_required(VERSION 3.24)
project(homemind LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(HOMEMIND_BUILD_TESTS "Build the GoogleTest suites" ON)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(Dependencies)

# Strict warnings for our own targets only (never for third-party code).
add_library(homemind_warnings INTERFACE)
if(MSVC)
  target_compile_options(homemind_warnings INTERFACE /W4 /permissive-)
else()
  target_compile_options(homemind_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
                                                     -Wno-sign-conversion)
endif()

if(HOMEMIND_BUILD_TESTS)
  enable_testing()
endif()

add_subdirectory(devices-sim)
