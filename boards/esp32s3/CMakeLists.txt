# The bridge on an ESP32-S3 (README.md here): an ESP-IDF project.
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../bridge ${CMAKE_CURRENT_LIST_DIR}/devices)
# Only what main needs.
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(BRIDGE_COORDINATOR 1)
idf_build_set_property(BRIDGE_SEND 0) # as the IB01's default
idf_build_set_property(BRIDGE_RECORDS 0) # no local protocol is here yet
idf_build_set_property(BRIDGE_PROTOCOL_KVS 1) # the pretend devices try it

# The commit it is built from, as on the IB01.
execute_process(COMMAND git rev-parse --short=7 HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT commit)
    set(commit "unknown")
endif()
set(PROJECT_VER ${commit})
project(bridge_esp32s3 C CXX ASM)
