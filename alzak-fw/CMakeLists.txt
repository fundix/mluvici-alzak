# Alzak talking figure firmware for the M5Stack Atom Echo (ESP32).
# Spec: ../plan/Alzak_FW_ESP-IDF.md
cmake_minimum_required(VERSION 3.22)

set(PROJECT_VER "0.3.0-m3")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/idf_pin.cmake)

idf_build_set_property(MINIMAL_BUILD ON)
# The Hydro board (esp32c3) adds the Helix MP3 decoder: it keeps its own lock, so building one
# target never rewrites the lock of the other.
if(IDF_TARGET STREQUAL "esp32c3")
    idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.esp32c3")
endif()
project(alzak)

# Real devices accept signed updates only; the unsigned switch is for the unit test app.
if(CONFIG_ALZAK_OTA_UNSIGNED_FOR_TESTS)
    message(FATAL_ERROR "CONFIG_ALZAK_OTA_UNSIGNED_FOR_TESTS is for the unit test app only")
endif()
