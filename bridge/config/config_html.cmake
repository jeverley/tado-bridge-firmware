# The config page, compressed for config_html.S. config_html_add(<target>) is for a target of the
# folder that is being read.
set(CONFIG_HTML_DIR ${CMAKE_CURRENT_LIST_DIR})
function(config_html_add target)
    find_program(GZIP_EXE gzip REQUIRED)
    set(gz ${CMAKE_CURRENT_BINARY_DIR}/config_html/config.html.gz)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/config_html)
    add_custom_command(OUTPUT ${gz}
        COMMAND ${GZIP_EXE} -9nc ${CONFIG_HTML_DIR}/config.html > ${gz}
        DEPENDS ${CONFIG_HTML_DIR}/config.html
        VERBATIM)
    target_sources(${target} PRIVATE ${gz})
    set_source_files_properties(${CONFIG_HTML_DIR}/config_html.S PROPERTIES
        OBJECT_DEPENDS ${gz}
        COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_BINARY_DIR}/config_html") # Xtensa's gcc does not pass -I on
endfunction()
