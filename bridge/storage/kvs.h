#ifndef KVS_H
#define KVS_H

/* The bridge framework's key-value store (docs/bridge.md): what the
 * framework keeps (bridge/storage/snapshot.h), and a local protocol's own
 * state, for HomeKit its keys, pairings and setup information. Kept over
 * reboots in two storage slots. Those are the two units of BOARD_AREA_RECORD
 * (bridge/include/board_interface.h), a slot each.
 *
 * The whole store lives in RAM, as one packed arena, so a protocol's
 * calls never wait for the flash. The radio task, which
 * owns SPI1 and so the flash, writes the arena out at a quiet moment, as it
 * writes the config ETag (src/server/etag.h):
 *
 *   radio task: kvs_boot() once after flash_boot(), then kvs_is_due()
 *               and kvs_run() at a quiet moment of its loop;
 *   net task:   bridge_kvs_is_ready() and the store operations. The net task is
 *               the only writer of the arena.
 *
 * Power cuts: a write erases the older slot, programs the record with its
 * CRC-32 last, and reads it back; until then the other slot is the newest
 * valid record. A change made while a write is under way leaves that write
 * without its CRC, so a record never mixes two states of the arena, and the
 * next write carries the change. What was set in the KVS_SETTLE_MS
 * before a power cut is lost: at worst a pairing that just finished, which
 * the controller then repeats [I].
 *
 * Wear: writes follow changes only (for HomeKit a pairing added or removed, a
 * failed setup attempt counted, the configuration number), and changes that
 * come within KVS_SETTLE_MS of each other share one write. A change
 * that was undone by then is not written, as the arena is compared with the
 * newest record before anything is erased. A write that fails is tried again
 * after KVS_SETTLE_MS, then after twice as long each time, up to
 * KVS_RETRY_MAX_MS. What the bridge framework learns has limits of its
 * own (bridge/storage/snapshot.h). A protocol
 * must limit its own, so that a stranger on the network cannot wear the
 * sectors out.
 *
 * Hardware independent (tests/host/test_kvs.c): storage and lock
 * through bridge/include/board_interface.h, no logging. */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The arena: entries of domain u8 | key u8 | length u16 (LE) | value. What
 * the bridge framework keeps is 1042 bytes (bridge/storage/snapshot.h) and
 * the home set up with no server 894 (bridge/coordinator/zone_config.h),
 * with the time zone rule 51 more (bridge/coordinator/schedule.h).
 * The rest is for a local protocol: HomeKit's 16 pairings of 70 bytes are
 * 1184 with their headers, its setup information 420 and its configuration
 * about 60. An image for a server has less, as HomeKit has no RAM to spare
 * there. It refuses a store with more, which only a home with nearly
 * all of this in use and set up with no server leaves. */
#if BRIDGE_COORDINATOR
#define KVS_ARENA 3680u
#else
#define KVS_ARENA 3392u
#endif
#define KVS_VALUE_MAX    800u /* largest value: the zones set up with no server, 773 bytes */
#define KVS_SETTLE_MS    2000u
#define KVS_RETRY_MAX_MS 600000u

/* Record: magic u32 | version u16 | length u16 | seq u32 | arena | CRC-32,
 * little endian, in one 4 KB sector. */
#define KVS_MAGIC   0x31534B48u /* "HKS1" */
#define KVS_VERSION 1u
#define KVS_HDR     12u

/* --- Radio task ------------------------------------------------------------ */
struct kvs_boot_info {
    bool     flash; /* the flash was read: changes will be written */
    bool     found; /* a valid record was found */
    uint32_t seq;   /* its seq */
    uint16_t used;  /* bytes of arena in use */
};
/* Once, after flash_boot(): loads the newest valid record if flash_ok, then
 * makes the store ready. Without the flash the store lives in RAM only. */
void kvs_boot(bool flash_ok, struct kvs_boot_info *info);

/* A write is wanted and may start now. */
bool kvs_is_due(uint32_t now_ms);

enum kvs_run_rc {
    KVS_WROTE,      /* the record was written and read back */
    KVS_SAME,       /* the newest record holds it already: nothing erased */
    KVS_CHANGED,    /* the arena changed during the write; it will be redone */
    KVS_FLASH_FAIL, /* erase, program or read-back failed; retried later */
};
/* Writes the arena into the older slot. *seq: the record's seq. */
enum kvs_run_rc kvs_run(uint32_t now_ms, uint32_t *seq);

/* Factory reset, which keeps what the caller does not name (HomeKit's setup
 * information). In three steps,
 * so the net task stays the only writer of the arena:
 *
 *   radio task: bridge_kvs_reset_request() with the domains to drop;
 *   net task:   bridge_kvs_reset_apply() once bridge_kvs_reset_is_pending(): the
 *               domains go. The store refuses changes from the request on;
 *               if the net task does not answer, the radio task applies it
 *               instead, and only the task that claims it does;
 *   radio task: kvs_reset_finish() once bridge_kvs_reset_is_applied(): what is
 *               left is written into the older slot, then the other slot,
 *               which still holds the dropped keys, is erased.
 *
 * A power cut before the write is done leaves the old record, so the reset
 * did not happen; after it, the kept record is the newest. */
#define KVS_RESET_DROP_MAX 4u
/* True when the kept record is written and the other slot erased. */
bool kvs_reset_finish(uint32_t now_ms);

/* --- Net task ---------------------------------------------------------------- */
/* Reading and changing the arena, which a protocol may do too, and the first
 * steps of a reset: bridge/include/bridge.h. */

/* The entry is there, len bytes long, and holds these n bytes at off. */
bool kvs_is_same(uint8_t domain, uint8_t key, size_t len, size_t off, const void *val, size_t n);

/* The flash holds what the arena does. */
bool kvs_is_saved(void);
/* Bytes of arena in use. */
size_t kvs_used_get(void);

#endif
