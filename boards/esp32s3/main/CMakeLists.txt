set(ib01 ${CMAKE_CURRENT_LIST_DIR}/../../../src/board) # coord_sntp.[ch] alone, and button.[ch] beside it
set(srcs main.c settings.c setup_page.c wifi_form.c core.c model.c storage.c
    network.c time_client.c web_socket.c config_button.c update.c
    ${ib01}/../button.c ${ib01}/coord_sntp.c)
if(CONFIG_BRIDGE_NETWORK_EMULATOR)
    list(APPEND srcs network_emulator.c)
else()
    list(APPEND srcs network_wifi.c)
endif()
if(CONFIG_BRIDGE_SCREEN)
    list(APPEND srcs screen.c screen_text.c)
endif()
# WHOLE_ARCHIVE: the framework calls back into this component, which the linker
# would otherwise have passed by then.
idf_component_register(SRCS ${srcs} PRIV_INCLUDE_DIRS . ../variants ${ib01}
    PRIV_REQUIRES bridge bootloader_support devices esp_driver_gpio esp_driver_i2c app_update esp_app_format esp_eth esp_event esp_http_server esp_lcd esp_netif
        esp_partition esp_timer esp_wifi lwip mbedtls nvs_flash
    WHOLE_ARCHIVE)
include(${CMAKE_CURRENT_LIST_DIR}/board_id.cmake)
target_compile_definitions(${COMPONENT_LIB} PRIVATE BOARD_ID="${board_id}")
