# The bridge framework as an ESP-IDF component (docs/bridge-framework.md). The
# project that uses it sets, before project():
#   BRIDGE_COORDINATOR  1: no server, the framework runs the home; 0: a server does
#   BRIDGE_SEND         1: commands and schedules are sent; 0: only logged
#   BRIDGE_RECORDS      1: a local protocol has records of its own, only with
#                          no server; 0, or not set: none
#   BRIDGE_PROTOCOL_KVS 1: a local protocol has a key-value store; 0, or not
#                          set: none
# and has a component that provides include/board_interface.h. The IB01's own
# build lists these files itself (cmake/CMakeLists.txt).
idf_build_get_property(coordinator BRIDGE_COORDINATOR)
idf_build_get_property(send BRIDGE_SEND)
idf_build_get_property(records BRIDGE_RECORDS)
if(NOT records)
    set(records 0)
endif()
idf_build_get_property(protocol_kvs BRIDGE_PROTOCOL_KVS)
if(NOT protocol_kvs)
    set(protocol_kvs 0)
endif()

set(srcs
    core/coap.c core/members.c core/relay.c core/manage.c
    bridge.c bridge_configure.c bridge_network.c command.c
    model/device.c model/device_slot.c model/system.c model/zone.c
    messaging/exchange.c
    storage/flash_wipe.c storage/kvs.c storage/snapshot.c)
if(coordinator)
    list(APPEND srcs
        coordinator/request.c coordinator/schedule.c coordinator/time_zone.c
        coordinator/utc_clock.c coordinator/zone_config.c
        storage/flash_pair.c storage/schedule_store.c
        config/config_access.c config/config_change.c config/config_home.c config/config_html.S
        config/config_lock.c config/config_page.c config/config_schedule.c config/config_state.c
        config/config_status.c)
    if(records)
        list(APPEND srcs storage/records.c)
    endif()
else()
    list(APPEND srcs core/uplink_hold.c status/status_page.c)
endif()

idf_component_register(SRCS ${srcs} INCLUDE_DIRS include PRIV_INCLUDE_DIRS .)
target_compile_definitions(${COMPONENT_LIB} PUBLIC
    BRIDGE_COORDINATOR=${coordinator} BRIDGE_SEND=${send}
    BRIDGE_RECORDS=${records} BRIDGE_PROTOCOL_KVS=${protocol_kvs})
if(coordinator) # after the registration: a component's file is first read as a script
    set_source_files_properties(config/config_html.S PROPERTIES
        OBJECT_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/config/config.html
        COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_LIST_DIR}") # Xtensa's gcc does not pass -I on
endif()
