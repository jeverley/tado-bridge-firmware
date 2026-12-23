#ifndef PRETEND_CHIP_H
#define PRETEND_CHIP_H

/* Once a pass from the bridge's task: when all frames have been sent, the log says
 * what became of them (pretend_chip.c). */
void pretend_chip_poll(void);

#endif
