set(host ${CMAKE_CURRENT_LIST_DIR}/../../../../tests/host)
set(bridge ${CMAKE_CURRENT_LIST_DIR}/../../../../bridge)
idf_component_register(SRCS main.c ${host}/test_bridge.c
    PRIV_INCLUDE_DIRS ${host} ${bridge} PRIV_REQUIRES bridge WHOLE_ARCHIVE)
set_source_files_properties(${host}/test_bridge.c PROPERTIES COMPILE_DEFINITIONS main=test_main)
