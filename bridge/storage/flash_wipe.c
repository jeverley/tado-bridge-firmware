/* Erasing what a reset takes away (bridge/storage/flash_wipe.h). */
#include "storage/flash_wipe.h"

#include "bridge_protocol_storage.h"

#include <stddef.h>
#include <stdint.h>

static bool blank(enum board_area a, unsigned unit) {
    uint8_t b[BOARD_FLASH_XFER];
    for (uint32_t at = 0; at < BOARD_FLASH_UNIT; at += sizeof b) {
        if (!board_flash_read(a, unit * BOARD_FLASH_UNIT + at, b, sizeof b)) {
            return false;
        }
        for (size_t i = 0; i < sizeof b; i++) {
            if (b[i] != 0xFFu) {
                return false;
            }
        }
    }
    return true;
}

bool flash_unit_wipe(enum board_area a, unsigned unit, bool *erased) {
    if (blank(a, unit)) {
        return true;
    }
    board_flash_open(a);
    *erased       = true;
    const bool ok = board_flash_erase(a, unit);
    board_flash_close(a);
    return ok && blank(a, unit);
}

bool flash_units_wipe(enum board_area a, unsigned first, unsigned end) {
    bool ok = true, erased;
    for (unsigned u = first; u < end; u++) {
        ok = flash_unit_wipe(a, u, &erased) && ok;
    }
    return ok;
}

/* By its first chunk: a write begins there, with the mark. False if it cannot be read. */
static bool look(enum board_area a, unsigned unit, uint32_t mark, bool *own) {
    uint8_t b[BOARD_FLASH_XFER];
    if (!board_flash_read(a, unit * BOARD_FLASH_UNIT, b, sizeof b)) {
        return false;
    }
    const uint32_t m =
        (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    bool empty = true;
    for (size_t i = 0; i < sizeof b; i++) {
        empty = empty && b[i] == 0xFFu;
    }
    /* Blank there and not further on: a power cut stopped an erase. */
    *own = m == mark || (empty && blank(a, unit));
    return true;
}

bool flash_units_are_own(enum board_area a, unsigned units, uint32_t mark) {
    bool own = true;
    for (unsigned u = 0; u < units && own; u++) {
        own = look(a, u, mark, &own) && own;
    }
    return own;
}

enum flash_claim flash_unit_claim(enum board_area a, unsigned unit, uint32_t mark) {
    bool own, erased;
    for (unsigned i = 0; i < 2u; i++) {
        if (!look(a, unit, mark, &own) || own) {
            return FLASH_CLAIM_OWN;
        }
    }
    return flash_unit_wipe(a, unit, &erased) ? FLASH_CLAIM_ERASED : FLASH_CLAIM_FAILED;
}

bool bridge_protocol_storage_erase(void) {
    return flash_units_wipe(BOARD_AREA_PROTOCOL, 0, BOARD_PROTOCOL_UNITS);
}
