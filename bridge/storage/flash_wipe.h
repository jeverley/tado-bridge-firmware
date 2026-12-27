#ifndef FLASH_WIPE_H
#define FLASH_WIPE_H

/* Erasing what a reset takes away (docs/local-apps.md). All that a local protocol keeps lies in
 * BOARD_AREA_PROTOCOL, so a factory reset can clear it in every image, also one that has no
 * protocol or another one: the keys of its apps would stay in the flash otherwise.
 *
 * The flash's task only. Hardware independent; host tests tests/host/test_flash_wipe.c. */

#include "board_interface.h"

#include <stdbool.h>
#include <stdint.h>

/* Erases a unit and checks that it is blank. One that is blank already is left alone. *erased: it
 * was erased. */
bool flash_unit_wipe(enum board_area a, unsigned unit, bool *erased);
/* The units from first up to, not including, end: as much as goes if one fails, and false then. */
bool flash_units_wipe(enum board_area a, unsigned first, unsigned end);
/* An area that images share: a unit is this image's own if it is blank or begins with mark (little
 * endian). True if all are; a read that fails says no. */
bool flash_units_are_own(enum board_area a, unsigned units, uint32_t mark);
/* Erases a unit that is another image's. Only if two reads say so, as a passing read error must not
 * cost a key. */
enum flash_claim {
    FLASH_CLAIM_OWN, /* or it could not be read: left alone */
    FLASH_CLAIM_ERASED,
    FLASH_CLAIM_FAILED,
};
enum flash_claim flash_unit_claim(enum board_area a, unsigned unit, uint32_t mark);

#endif
