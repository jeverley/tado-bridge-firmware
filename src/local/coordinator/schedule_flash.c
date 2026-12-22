/* The schedules' sectors on the bridge's flash (src/flash_layout.h), through
 * src/store.h. Radio task only. */
#include "schedule_store.h"

#include "flash_layout.h"
#include "mx25r.h"
#include "store.h"

_Static_assert(SCHEDULE_STORE_XFER == STORE_XFER_MAX, "a chunk is one flash transfer");
_Static_assert(SCHEDULE_STORE_SECTOR == FLASH_SECTOR, "a sector");
_Static_assert(2u * SCHEDULE_STORE_SLOTS * FLASH_SECTOR
                   == FLASH_SCHEDULES_END - FLASH_SCHEDULES_BEGIN,
               "two sectors a slot");

static uint32_t addr(unsigned sector, uint32_t off) {
    return FLASH_SCHEDULES_BEGIN + sector * FLASH_SECTOR + off;
}

void schedule_store_port_open(void) {
    (void)mx25r_area(MX25R_AREA_SCHEDULES);
}

void schedule_store_port_close(void) {
    (void)mx25r_area(MX25R_AREA_RECORDS);
}

bool schedule_store_port_read(unsigned sector, uint32_t off, uint8_t *dst, size_t n) {
    return store_port_read(addr(sector, off), dst, n);
}

bool schedule_store_port_program(unsigned sector, uint32_t off, const uint8_t *src, size_t n) {
    return store_port_program(addr(sector, off), src, n);
}

bool schedule_store_port_erase(unsigned sector) {
    return store_port_erase(addr(sector, 0));
}
