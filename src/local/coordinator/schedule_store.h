#ifndef SCHEDULE_STORE_H
#define SCHEDULE_STORE_H

/* The zones' schedules in the external flash (docs/schedules.md "Limits,
 * storage and cost"): a record for each zone, in two sectors of its own, so
 * an edit writes only its zone.
 *
 * The flash shares its bus with the radio and belongs to the radio task
 * (docs/design.md "Sharing SPI1 with the radio"). So the net task asks: it
 * fills in the one job there is and posts it, and the radio task does it at
 * its next quiet moment, like its other flash work. Nobody waits: the net
 * task looks at schedule_store_busy() at a later pass. The radio task's loop
 * looks every 100 ms at the latest, and a device being reached holds it up
 * for about 2 s more.
 *
 * A record: magic u32 | version u16 | length u16 | seq u32 | payload |
 * CRC-32, little endian. A write goes to the older of the two sectors, the
 * CRC last, and is read back, so a power cut leaves the schedule before. A
 * record that would be the same is not written.
 *
 * Hardware independent; host test tests/host/test_coord_schedule.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SCHEDULE_STORE_SLOTS   17u         /* 16 rooms and the hot water */
#define SCHEDULE_STORE_MAX     268u        /* payload: zone u8 | flags u8 | the schedule */
#define SCHEDULE_STORE_MAGIC   0x314B4557u /* "WEK1" */
#define SCHEDULE_STORE_VERSION 1u
#define SCHEDULE_STORE_HDR     12u
#define SCHEDULE_STORE_NONE    0xFFu

/* --- Net task ---------------------------------------------------------------------- */
/* The radio task has looked at the flash; before that nothing else here may
 * be called. */
bool schedule_store_ready(void);
/* A job is posted and not done. The rest here only while there is none. */
bool schedule_store_busy(void);
/* Whose schedule the slot holds, SCHEDULE_STORE_NONE for nobody's. */
uint8_t schedule_store_zone(unsigned slot);
/* The payload of the last job, which stays until the next one. For a write
 * it is filled in first. */
uint8_t *schedule_store_payload(void);
void     schedule_store_read(unsigned slot);
/* n 0 empties the slot. */
void schedule_store_write(unsigned slot, size_t n);
/* How the last job went, and the payload's length. */
bool schedule_store_ok(size_t *n);

/* --- Radio task -------------------------------------------------------------------- */
void schedule_store_boot(bool flash_ok);
bool schedule_store_due(void);
/* At a quiet moment. True if it erased a sector. */
bool schedule_store_run(void);
/* Factory reset: every schedule goes, whatever the net task has asked for, and
 * the bridge restarts next. Of a zone's two records the older goes first,
 * so a power cut leaves the zone its schedule or none, never an earlier one.
 * Blank sectors are left alone. False if one could not be erased. */
bool schedule_store_erase_all(void);

/* --- Port (src/local/coordinator/schedule_flash.c) ------------------------------------------- */
/* Sectors 2 * slot and 2 * slot + 1. A program is at most SCHEDULE_STORE_XFER
 * bytes and aligned to it; open() before an erase or a program, close()
 * after. */
#define SCHEDULE_STORE_XFER   64u
#define SCHEDULE_STORE_SECTOR 4096u
void schedule_store_port_open(void);
void schedule_store_port_close(void);
bool schedule_store_port_read(unsigned sector, uint32_t off, uint8_t *dst, size_t n);
bool schedule_store_port_program(unsigned sector, uint32_t off, const uint8_t *src, size_t n);
bool schedule_store_port_erase(unsigned sector);

#endif
