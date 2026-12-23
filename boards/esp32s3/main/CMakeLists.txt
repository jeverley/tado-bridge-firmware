set(ib01 ${CMAKE_CURRENT_LIST_DIR}/../../../src/board) # coord_sntp.[ch] alone
set(srcs main.c core.c model.c storage.c no_pairing.c
    network.c time_client.c status_socket.c ${ib01}/coord_sntp.c)
if(CONFIG_BRIDGE_NETWORK_EMULATOR)
    list(APPEND srcs network_emulator.c)
else()
    list(APPEND srcs network_wifi.c)
endif()
if(CONFIG_BRIDGE_PRETEND_DEVICES)
    list(APPEND srcs pretend_devices.c)
else()
    list(APPEND srcs no_radio.c)
endif()
# WHOLE_ARCHIVE: the framework calls back into this component, which the linker
# would otherwise have passed by then.
idf_component_register(SRCS ${srcs} PRIV_INCLUDE_DIRS . ${ib01}
    PRIV_REQUIRES bridge bootloader_support esp_app_format esp_eth esp_event esp_netif
        esp_partition esp_timer esp_wifi lwip nvs_flash
    WHOLE_ARCHIVE)
