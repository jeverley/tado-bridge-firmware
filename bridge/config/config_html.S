/* The page as it is (config.html), between two marks. */
    .section .rodata.config_html, "a"
    .global config_html, config_html_end
config_html:
    .incbin "config/config.html"
config_html_end:
    .byte 0
#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack, "", %progbits
#endif
