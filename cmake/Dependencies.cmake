# Third-party dependencies for the C++ side of HomeMind.
#
# All dependencies are fetched with FetchContent at pinned versions so that a local build and the
# Docker build are identical and need nothing but a compiler, CMake and git.
# Only host-side code (devices-sim/app, devices-sim/sim, gateway) links against them: the portable
# `homemind_core` library deliberately depends on the C++ standard library only.

include(FetchContent)

# Some upstream projects still declare cmake_minimum_required(< 3.5), which CMake 4 rejects.
if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
endif()

# Everything third-party is built as static libraries -> self-contained binaries, tiny runtime images.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# --- spdlog (logging) ---------------------------------------------------------------------------
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(spdlog
  URL https://github.com/gabime/spdlog/archive/refs/tags/v1.17.0.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# --- yaml-cpp (configuration files) --------------------------------------------------------------
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(yaml-cpp
  URL https://github.com/jbeder/yaml-cpp/archive/refs/tags/yaml-cpp-0.9.0.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# --- paho-mqtt-cpp (MQTT client), with the bundled paho-mqtt-c -----------------------------------
# TLS is not needed on the internal Docker network; enabling it later only requires OpenSSL.
set(PAHO_WITH_MQTT_C ON CACHE BOOL "" FORCE)
set(PAHO_WITH_SSL OFF CACHE BOOL "" FORCE)
set(PAHO_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(PAHO_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(PAHO_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(PAHO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PAHO_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(PAHO_BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
FetchContent_Declare(paho-mqtt-cpp
  GIT_REPOSITORY https://github.com/eclipse-paho/paho.mqtt.cpp.git
  GIT_TAG v1.6.0
  GIT_SHALLOW TRUE
  GIT_SUBMODULES externals/paho.mqtt.c)

FetchContent_MakeAvailable(spdlog yaml-cpp paho-mqtt-cpp)

# --- GoogleTest (tests only) ---------------------------------------------------------------------
if(HOMEMIND_BUILD_TESTS)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_Declare(googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(googletest)
endif()
