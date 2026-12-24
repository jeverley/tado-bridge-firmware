/* The page as it is (setup.html), between two marks. */
    .section .rodata.setup_html, "a"
    .global setup_html, setup_html_end
setup_html:
    .incbin "setup/setup.html"
setup_html_end:
    .byte 0
#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack, "", %progbits
#endif
