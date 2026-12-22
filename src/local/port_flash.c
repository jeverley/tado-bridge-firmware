/* The framework's storage (framework/include/framework_port.h) on the bridge's
 * external flash: the two areas of src/flash_layout.h, through src/store.h,
 * with the flash driver's writes allowed in the one area alone
 * (src/mx25r.h). Radio task only. */
#include "framework_port.h"

#include "flash_layout.h"
#include "mx25r.h"
#include "server_mode.h"
#include "store.h"

_Static_assert(PORT_FLASH_XFER == STORE_XFER_MAX, "a chunk is one flash transfer");
_Static_assert(PORT_FLASH_UNIT == FLASH_SECTOR, "a unit is one sector");
_Static_assert(FLASH_LOCAL_END - FLASH_LOCAL_BEGIN == PORT_RECORD_UNITS * FLASH_SECTOR, "its size");
_Static_assert(FLASH_SCHEDULES_END - FLASH_SCHEDULES_BEGIN == PORT_SCHEDULES_UNITS * FLASH_SECTOR,
               "its size");

static uint32_t addr(enum port_area a, uint32_t off) {
    return (a == PORT_AREA_RECORD ? FLASH_LOCAL_BEGIN : FLASH_SCHEDULES_BEGIN) + off;
}

static unsigned units(enum port_area a) {
    return a == PORT_AREA_RECORD ? PORT_RECORD_UNITS : PORT_SCHEDULES_UNITS;
}

static bool inside(enum port_area a, uint32_t off, size_t n) {
    const uint32_t size = units(a) * PORT_FLASH_UNIT;
    return off <= size && n <= size - off;
}

void port_flash_open(enum port_area a) {
#if SERVER_MODE_NONE
    (void)mx25r_area(a == PORT_AREA_RECORD ? MX25R_AREA_LOCAL : MX25R_AREA_SCHEDULES);
#else
    if (a == PORT_AREA_RECORD) { /* beside a server there are no schedules */
        (void)mx25r_area(MX25R_AREA_LOCAL);
    }
#endif
}

void port_flash_close(enum port_area a) {
    (void)a;
    (void)mx25r_area(MX25R_AREA_RECORDS);
}

bool port_flash_read(enum port_area a, uint32_t off, uint8_t *dst, size_t n) {
    return inside(a, off, n) && store_port_read(addr(a, off), dst, n);
}

bool port_flash_program(enum port_area a, uint32_t off, const uint8_t *src, size_t n) {
    return inside(a, off, n) && store_port_program(addr(a, off), src, n);
}

bool port_flash_erase(enum port_area a, unsigned unit) {
    return unit < units(a) && store_port_erase(addr(a, unit * PORT_FLASH_UNIT));
}
