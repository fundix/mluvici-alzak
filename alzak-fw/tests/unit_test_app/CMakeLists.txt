# Unit tests for the Alzak components. Runs on the ESP32 or in QEMU:
#   scripts/qemu_unit_tests.sh
cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/idf_pin.cmake)

idf_build_set_property(MINIMAL_BUILD ON)
project(alzak_unit_tests)
