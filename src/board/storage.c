/* The framework's storage (bridge/include/board_interface.h) on the bridge's
 * external flash: its three areas of src/flash_layout.h, through src/store.h,
 * with the flash driver's writes allowed in the one area alone
 * (src/mx25r.h). Radio task only. */
#include "board_interface.h"

#include "flash_layout.h"
#include "mx25r.h"
#include "server_mode.h"
#include "store.h"

_Static_assert(BOARD_FLASH_XFER == STORE_XFER_MAX, "a chunk is one flash transfer");
_Static_assert(BOARD_FLASH_UNIT == FLASH_SECTOR, "a unit is one sector");
_Static_assert(FLASH_LOCAL_END - FLASH_LOCAL_BEGIN == BOARD_RECORD_UNITS * FLASH_SECTOR,
               "its size");
_Static_assert(FLASH_SCHEDULES_END - FLASH_SCHEDULES_BEGIN == BOARD_SCHEDULES_UNITS * FLASH_SECTOR,
               "its size");

_Static_assert(FLASH_PROTOCOL_END - FLASH_PROTOCOL_BEGIN == BOARD_PROTOCOL_UNITS * FLASH_SECTOR,
               "its size");

static const struct {
    uint32_t begin, units;
} areas[] = {
    [BOARD_AREA_RECORD]    = {FLASH_LOCAL_BEGIN, BOARD_RECORD_UNITS},
    [BOARD_AREA_SCHEDULES] = {FLASH_SCHEDULES_BEGIN, BOARD_SCHEDULES_UNITS},
    [BOARD_AREA_PROTOCOL]  = {FLASH_PROTOCOL_BEGIN, BOARD_PROTOCOL_UNITS},
};

static uint32_t addr(enum board_area a, uint32_t off) {
    return areas[a].begin + off;
}

static bool inside(enum board_area a, uint32_t off, size_t n) {
    const uint32_t size = areas[a].units * BOARD_FLASH_UNIT;
    return off <= size && n <= size - off;
}

/* An area this image does not have is not opened, and src/mx25r.c refuses a write there. */
void board_flash_open(enum board_area a) {
    if (a == BOARD_AREA_RECORD) {
        (void)mx25r_area(MX25R_AREA_LOCAL);
    }
#if SERVER_MODE_NONE
    if (a == BOARD_AREA_SCHEDULES) {
        (void)mx25r_area(MX25R_AREA_SCHEDULES);
    }
#endif
    if (a == BOARD_AREA_PROTOCOL) { /* in every image, for the factory reset */
        (void)mx25r_area(MX25R_AREA_PROTOCOL);
    }
}

void board_flash_close(enum board_area a) {
    (void)a;
    (void)mx25r_area(MX25R_AREA_RECORDS);
}

bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n) {
    return inside(a, off, n) && store_port_read(addr(a, off), dst, n);
}

bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n) {
    return inside(a, off, n) && store_port_program(addr(a, off), src, n);
}

bool board_flash_erase(enum board_area a, unsigned unit) {
    return unit < areas[a].units && store_port_erase(addr(a, unit * BOARD_FLASH_UNIT));
}
