set(srcs main.c core.c model.c storage.c no_pairing.c)
if(CONFIG_BRIDGE_PRETEND_DEVICES)
    list(APPEND srcs pretend_devices.c)
else()
    list(APPEND srcs no_radio.c)
endif()
# WHOLE_ARCHIVE: the framework calls back into this component, which the linker
# would otherwise have passed by then.
idf_component_register(SRCS ${srcs}
    PRIV_REQUIRES bridge bootloader_support esp_app_format esp_partition esp_timer
    WHOLE_ARCHIVE)
