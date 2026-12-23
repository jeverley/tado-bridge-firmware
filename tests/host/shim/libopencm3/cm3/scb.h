/* Host stand-in for libopencm3/cm3/scb.h: what src/fwupd_task.c needs. */
#ifndef HOST_SHIM_SCB_H
#define HOST_SHIM_SCB_H

void scb_reset_system(void);

#endif
