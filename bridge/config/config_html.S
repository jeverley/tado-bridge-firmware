/* The page (config_html.sh), compressed by the build with "gzip -9n", between two marks. */
    .section .rodata.config_html, "a"
    .global config_html, config_html_end
config_html:
    .incbin "config.html.gz"
config_html_end:
    .byte 0
#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack, "", %progbits
#endif
