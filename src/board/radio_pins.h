/* What the radio task needs of the IB01's processor beside the SPI bus
 * (src/spi1.h) and the clock (src/timebase.h): the radio's two signal pins,
 * their interrupts and a critical section that holds them off. Each board that
 * runs the radio code has a header of this name with these functions. Always
 * inline here, as the interrupts use them on the way to an Enhanced ACK. */
#ifndef RADIO_PINS_H
#define RADIO_PINS_H

#include "board.h"

#include "FreeRTOS.h"
#include "task.h"

#include <libopencm3/cm3/nvic.h>
#include <libopencm3/stm32/exti.h>
#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/rcc.h>

#include <stdbool.h>

#define RADIO_PINS_INLINE __attribute__((always_inline)) static inline

/* The names of src/radio_cc110l_rx.c's two handlers: GDO0, both edges, and GDO2,
 * rising edge. Here the vector table's. Both run at one priority, so neither
 * interrupts the other. */
#define RADIO_GDO0_ISR exti0_isr
#define RADIO_GDO2_ISR exti1_isr

/* FreeRTOS FromISR calls need a numeric priority >= 5 (FreeRTOSConfig.h,
 * configMAX_SYSCALL_INTERRUPT_PRIORITY = 0x50). */
#define GDO_IRQ_PRIO (5u << 4)
_Static_assert(GDO_IRQ_PRIO >= configMAX_SYSCALL_INTERRUPT_PRIORITY, "FromISR needs prio >= 5");

RADIO_PINS_INLINE bool radio_gdo0_is_high(void) {
    return gpio_get(GPIOA, BOARD_GDO0_PIN) != 0;
}

/* First thing in each handler: take note of the edge that called it. */
RADIO_PINS_INLINE void radio_gdo0_irq_clear(void) {
    exti_reset_request(EXTI0);
}
RADIO_PINS_INLINE void radio_gdo2_irq_clear(void) {
    exti_reset_request(EXTI1);
}

/* Once, before the others: both off, but ready. */
RADIO_PINS_INLINE void radio_gdo_irqs_setup(void) {
    rcc_periph_clock_enable(RCC_SYSCFG); /* rm0383.txt:6122 */
    exti_disable_request(EXTI0 | EXTI1);
    exti_select_source(EXTI0 | EXTI1, GPIOA);   /* SYSCFG_EXTICR1, rm0383.txt:11032-11050 */
    exti_set_trigger(EXTI0, EXTI_TRIGGER_BOTH); /* RTSR + FTSR both set, rm0383.txt:11173-11174 */
    exti_set_trigger(EXTI1, EXTI_TRIGGER_RISING);
    nvic_set_priority(NVIC_EXTI0_IRQ, GDO_IRQ_PRIO);
    nvic_set_priority(NVIC_EXTI1_IRQ, GDO_IRQ_PRIO);
    nvic_enable_irq(NVIC_EXTI0_IRQ);
    nvic_enable_irq(NVIC_EXTI1_IRQ);
}
/* Forget every edge so far. EXTI_IMR is read-modify-written by the next two:
 * call these three inside the critical section, or in a handler. */
RADIO_PINS_INLINE void radio_gdo_irqs_forget(void) {
    exti_reset_request(EXTI0 | EXTI1);
    nvic_clear_pending_irq(NVIC_EXTI0_IRQ);
    nvic_clear_pending_irq(NVIC_EXTI1_IRQ);
}
RADIO_PINS_INLINE void radio_gdo_irqs_on(void) {
    exti_enable_request(EXTI0 | EXTI1);
}
RADIO_PINS_INLINE void radio_gdo_irqs_off(void) {
    exti_disable_request(EXTI0 | EXTI1);
}

/* Holds the two interrupts off. Radio task only; short, and nothing in between
 * may block. */
RADIO_PINS_INLINE void radio_critical_enter(void) {
    taskENTER_CRITICAL();
}
RADIO_PINS_INLINE void radio_critical_exit(void) {
    taskEXIT_CRITICAL();
}

#endif
