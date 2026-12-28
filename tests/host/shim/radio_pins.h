/* Host stand-in for the board's radio_pins.h (src/board/radio_pins.h): the pin
 * read of src/radio_cc110l_rx.c and _tx.c, which the test program defines. It
 * calls the handler of src/radio_cc110l_rx.c itself, so the interrupts need no set-up. */
#ifndef RADIO_PINS_H
#define RADIO_PINS_H

#include <stdbool.h>

bool radio_gdo0_is_high(void);

#define RADIO_GDO0_ISR gdo0_isr
#define RADIO_GDO2_ISR gdo2_isr
void RADIO_GDO0_ISR(void);
void RADIO_GDO2_ISR(void);

#define radio_gdo0_irq_clear()  ((void)0)
#define radio_gdo2_irq_clear()  ((void)0)
#define radio_gdo_irqs_setup()  ((void)0)
#define radio_gdo_irqs_forget() ((void)0)
#define radio_gdo_irqs_on()     ((void)0)
#define radio_gdo_irqs_off()    ((void)0)
#define radio_critical_enter()  ((void)0)
#define radio_critical_exit()   ((void)0)

#endif
