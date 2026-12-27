/* Enough of a start for replay_m4.c on QEMU's mps2-an386, with semihosting. */
extern unsigned _bss[], _ebss[], _stack[];
extern int      main(void);
extern void     initialise_monitor_handles(void);
extern void     exit(int code);
void            m4_reset(void);
void            m4_fault(void);
void            m4_reset(void) {
    for (unsigned *p = _bss; p < _ebss;) {
        *p++ = 0;
    }
    *(volatile unsigned *)0xE000ED88 |= 0xFu << 20; /* the FPU */
    initialise_monitor_handles();
    exit(main());
}
void m4_fault(void) {
    for (;;) {
        __asm volatile("bkpt 0");
    }
}
__attribute__((section(".vectors"), used)) void *const m4_vectors[16] = {
    _stack, m4_reset, m4_fault, m4_fault, m4_fault, m4_fault, m4_fault};
