# The host test of the framework as a whole, tests/host/test_bridge.c, on an
# ESP32-S3's processor. Its board is the test's own, made of plain RAM.
#   idf.py -DCOORDINATOR=0|1 ...
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../../bridge)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(NOT DEFINED COORDINATOR)
    set(COORDINATOR 1)
endif()
idf_build_set_property(BRIDGE_COORDINATOR ${COORDINATOR})
idf_build_set_property(BRIDGE_SEND 1)
project(framework_test C CXX ASM)
