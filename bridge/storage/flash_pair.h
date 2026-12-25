#ifndef FLASH_PAIR_H
#define FLASH_PAIR_H

/* Records in the external flash, each in two sectors of its own, for the schedules
 * (storage/schedule_store.h) and a local protocol's records (storage/records.h).
 *
 * A record: magic u32 | version u16 | length u16 | seq u32 | payload | CRC-32, little endian. A
 * write goes to the older of the two sectors, the CRC last, and is read back, so a power cut leaves
 * the record before. One that would be the same is not written. The payload is never copied here.
 *
 * The flash's task only. Hardware independent; host tests tests/host/test_schedule.c and
 * test_records.c. */

#include "board_interface.h"
#include "bridge_records.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FLASH_PAIR_HDR 12u
/* What a sector needs beside the payload. */
#define FLASH_PAIR_EXTRA (FLASH_PAIR_HDR + 4u)

struct flash_pair {
    uint32_t seq;
    bool     found;  /* a valid record */
    uint8_t  newest; /* which of its two sectors holds it */
};

struct flash_pairs {
    enum board_area    area;
    uint32_t           magic;
    uint16_t           version;
    uint16_t           max; /* bytes of payload */
    uint8_t            count;
    struct flash_pair *pair;
};

/* What the flash holds. */
void flash_pair_boot(const struct flash_pairs *f, unsigned i);
/* False if there is none, it is longer than max or it can no longer be read whole; out then holds
 * anything. */
bool flash_pair_read(const struct flash_pairs *f, unsigned i, void *out, size_t max, size_t *n);
/* *erased: a sector was erased. */
bool flash_pair_write(const struct flash_pairs *f,
                      unsigned                  i,
                      const struct bridge_part *parts,
                      unsigned                  count,
                      bool                     *erased);
/* Both sectors, the older first, so a power cut leaves the last record or none, never an earlier
 * one. If the older cannot be erased, the newer stays for the same reason. Blank sectors are left
 * alone. */
bool flash_pair_erase(const struct flash_pairs *f, unsigned i, bool *erased);
/* For a reset: all of them, and as much as goes if one fails. The bridge restarts next. If the
 * older of two cannot be erased, it counts again then, and the reset is said to have failed. */
bool flash_pair_erase_all(const struct flash_pairs *f);

#endif
