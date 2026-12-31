#ifndef HK_MFI_H
#define HK_MFI_H

/* The MFi coprocessor, MFI337S3959 (docs/homekit.md "MFi coprocessor",
 * stage H5): the ADK's HAPPlatformMFiHWAuth on the bridge's I2C bus.
 *
 * Read and sign only (CLAUDE.md hard rules, fork owner 2026-12-21). The
 * firmware reads the chip (versions, device ID, certificate, status),
 * writes a challenge, reads the signature, and nothing else:
 * HAPPlatformMFiHWAuthWrite() refuses every write but those of a
 * signature, each by its register, length and value (hk_mfi.c,
 * write_allowed()). Nothing read from the chip is logged, beyond which
 * address answered and whether its version is one the ADK knows.
 * Only HOMEKIT=1 images build this; every other image never touches the
 * bus (src/board.c).
 *
 * Where it sits (docs/homekit.md "MFi coprocessor", question Q4): I2C1 on
 * PB6 (SCL) and PB7 (SDA), the pins with the external pull-ups
 * (docs/boards/ib01/hardware.md:68) and the STM32F411's I2C1 pair; 7-bit address 0x10
 * or 0x11, which the chip's RST pin selects (HomeKitADK/PAL/Raspi/
 * HAPPlatformMFiHWAuth.c:28-38). hk_mfi_probe() reads the version
 * register (0x00) at each in turn and takes the first that answers with
 * 2.0C (0x05) or 3.0 (0x07) (HAPMFiHWAuth+Types.h:412-431). If none does,
 * the bridge pairs without the chip, as before, and says so in the log.
 *
 * The chip sleeps between uses and does not acknowledge its address while
 * it wakes or signs, so each transfer is tried again for up to
 * HK_MFI_RETRY_MS, as the ADK's reference driver does (500 ms there). */

#include "HAP.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HK_MFI_ADDR_A    0x10u
#define HK_MFI_ADDR_B    0x11u
#define HK_MFI_RETRY_MS  500u
#define HK_MFI_READ_MAX  128u /* the ADK reads at most 128 bytes at once */
#define HK_MFI_WRITE_MAX 33u  /* the register and a 3.0 challenge (SHA-256) */

/* At boot, before the accessory server is made: the coprocessor for
 * HAPPlatform.authentication.mfiHWAuth, or NULL if none answered. */
HAPPlatformMFiHWAuthRef hk_mfi_probe(void);

/* --- Port: the bus (src/homekit/hk_mfi_i2c.c) -------------------------------------- */
enum hk_mfi_bus {
    HK_MFI_BUS_OK,
    HK_MFI_BUS_NACK, /* no acknowledge: the chip is asleep or busy, or absent */
    HK_MFI_BUS_FAIL, /* the bus hung or arbitration was lost */
};
/* Once, before the first transfer. */
void hk_mfi_bus_init(void);
/* One transfer each: START, the address, the bytes, STOP. */
enum hk_mfi_bus hk_mfi_bus_write(uint8_t addr, const uint8_t *bytes, size_t n);
enum hk_mfi_bus hk_mfi_bus_read(uint8_t addr, uint8_t *bytes, size_t n);
/* Waits about ms milliseconds between tries. */
void hk_mfi_port_wait_ms(unsigned ms);

#endif
