/* The radio's two signal pins, their interrupts and a critical section that
 * holds them off, for the shared radio code: the functions of the IB01's header
 * of this name (src/board/radio_pins.h). In cc1101.c and bus.c, or for the emulator in
 * pretend_chip.c. Both handlers run on the radio task's core. */
#ifndef RADIO_PINS_H
#define RADIO_PINS_H

#include "FreeRTOS.h"
#include "task.h"

#include <stdbool.h>

/* The core that has only the radio: its task and its interrupt. */
#define RADIO_CORE 1

/* src/radio_cc110l_rx.c: GDO0, both edges, and GDO2, rising edge. */
#define RADIO_GDO0_ISR radio_gdo0_isr
#define RADIO_GDO2_ISR radio_gdo2_isr
void RADIO_GDO0_ISR(void);
void RADIO_GDO2_ISR(void);

bool radio_gdo0_is_high(void);
void radio_gdo0_irq_clear(void);
void radio_gdo2_irq_clear(void);
void radio_gdo_irqs_setup(void);
void radio_gdo_irqs_forget(void);
void radio_gdo_irqs_on(void);
void radio_gdo_irqs_off(void);

/* Holds off this core's interrupts up to the radio's level. Radio task only, and
 * it may be entered again inside. */
extern portMUX_TYPE radio_mux;

static inline void radio_critical_enter(void) {
    taskENTER_CRITICAL(&radio_mux);
}
static inline void radio_critical_exit(void) {
    taskEXIT_CRITICAL(&radio_mux);
}

#endif
