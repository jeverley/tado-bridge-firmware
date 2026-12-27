/* A small CC110L behind the SPI1 functions, for the host tests of the radio
 * driver's transmit guard (#17). Included once by a test program, after
 * src/cc110l.c itself, so that the driver under test is the real one and
 * only the bus below it is simulated. The chip itself is in
 * cc110l_chip.h; here are the bus, the clock, the log and the panic. */
#ifndef CC110L_MODEL_H
#define CC110L_MODEL_H

#include "log.h"
#include "mac.h"
#include "spi1.h"
#include "timebase.h"
#include "txgate.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cc110l_chip.h"

/* --- The SPI1 functions the driver calls -------------------------------------- */
void spi1_lock(void) {
    if (chip.locked) {
        chip.misuse++;
    }
    chip.locked = true;
}

void spi1_unlock(void) {
    chip.locked = false;
}

void spi1_select(enum spi1_dev dev) {
    (void)dev;
    model_select();
}

void spi1_deselect(enum spi1_dev dev) {
    (void)dev;
    model_deselect();
}

bool spi1_select_from_isr(enum spi1_dev dev) {
    (void)dev;
    if (chip.cs_low) {
        return false;
    }
    if (chip.isr_skip) {
        chip.isr_skip--;
    } else if (chip.isr_refuse) {
        chip.isr_refuse--;
        return false;
    }
    model_select();
    return true;
}

void spi1_deselect_from_isr(enum spi1_dev dev) {
    (void)dev;
    model_deselect();
}

bool spi1_miso_high(void) {
    return model_miso_high();
}

uint8_t spi1_xfer(uint8_t out) {
    return model_xfer(out);
}

void spi1_read(uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = spi1_xfer(0);
    }
}

/* --- Clock, log and panic ------------------------------------------------------ */
uint32_t timebase_us(void) {
    return (uint32_t)model_now_us;
}

void delay_us(uint32_t us) {
    model_now_us += us + 1u;
}

void log_printf(const char *fmt, ...) {
    (void)fmt;
}

/* fw_panic never returns: in a test it jumps back to the PANICS() that
 * expected it, and ends the program anywhere else. The driver panics before
 * it touches the bus, so its state stays usable. */
static jmp_buf model_panic_env;
static bool    model_panic_armed;

void fw_panic(const char *what, const char *file, int line) {
    if (model_panic_armed) {
        model_panic_armed = false;
        chip.cs_low       = false;
        chip.locked       = false;
        longjmp(model_panic_env, 1);
    }
    printf("unexpected fw_panic: %s at %s:%d\n", what, file, line);
    exit(1);
}

/* Runs stmt and sets panicked to whether it called fw_panic. */
#define PANICS(stmt, panicked)              \
    do {                                    \
        model_panic_armed = true;           \
        if (setjmp(model_panic_env) == 0) { \
            stmt;                           \
            model_panic_armed = false;      \
            panicked          = false;      \
        } else {                            \
            panicked = true;                \
        }                                   \
    } while (0)

#endif
