# The devices' side of the board interface (include/devices.h), one of four by
# the project's configuration. The radio's code itself is shared with the IB01
# and is used where it is, in src/.
set(src ${CMAKE_CURRENT_LIST_DIR}/../../../src)
if(CONFIG_BRIDGE_DEVICES_CC1101 OR CONFIG_BRIDGE_DEVICES_PRETEND_CHIP)
    set(radio 1)
    set(shared
        airtime anchor_err ccm cca cc110l csl devlist extui freqoff icmp6 identity link
        lowpan mac msgq network pair pair_found pair_led pair_remote radio radio_bringup
        radio_cc110l_rx radio_cc110l_tx radio_csl radio_devlist radio_pair radio_rx relay store txgate
        txkind zone board/devices)
    list(TRANSFORM shared PREPEND ${src}/)
    list(TRANSFORM shared APPEND .c)
    set(listener ${CMAKE_CURRENT_LIST_DIR}/../listener)
    set(srcs ${shared} radio/start.c radio/storage.c radio/support.c ${listener}/listener.c
        ${listener}/listen_radio.c ${listener}/core/listen.c ${listener}/core/log_ring.c)
    if(CONFIG_BRIDGE_DEVICES_CC1101)
        list(APPEND srcs radio/cc1101.c)
    else()
        list(APPEND srcs radio/pretend_chip.c radio/pretend_network.c)
    endif()
    # This board's radio_pins.h, so its folder before src/. Of the framework's own
    # headers the shared code uses two.
    set(dirs radio shim ${listener} ${listener}/core ${src} ${src}/../bridge ${src}/../bridge/core)
    if(CONFIG_BRIDGE_DEVICES_PRETEND_CHIP)
        list(APPEND dirs ${src}/../tests/host)
    endif()
    set(fragment LDFRAGMENTS radio/linker.lf)
elseif(CONFIG_BRIDGE_DEVICES_PRETEND)
    set(srcs pretend_devices.c no_pairing.c)
else()
    set(srcs no_radio.c no_pairing.c)
endif()

# WHOLE_ARCHIVE: the framework calls back into this component.
idf_component_register(SRCS ${srcs} INCLUDE_DIRS include PRIV_INCLUDE_DIRS ${dirs}
    PRIV_REQUIRES bridge esp_driver_gpio esp_hw_support esp_partition esp_ringbuf esp_system
        esp_timer hal mbedtls nvs_flash soc
    ${fragment} WHOLE_ARCHIVE)

if(radio)
    # What the IB01's build sets (cmake/CMakeLists.txt). This board only listens.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        RADIO_TX_ALLOWED=0 RADIO_NET_CHANNEL=16 RADIO_ALLOW_CH26=0 RADIO_PSA=1
        RADIO_FP_COALESCE=1 BRIDGE_MODEL=1 STATUS_PAGE=0 HOMEKIT=0 MATTER=0
        SERVER_MODE_TADO=0 SERVER_MODE_NONE=1)
    # Log lines that are cut on purpose; the IB01's build has no such warning.
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
endif()
