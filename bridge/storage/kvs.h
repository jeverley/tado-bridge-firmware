#ifndef KVS_H
#define KVS_H

/* Two key-value stores (docs/bridge.md): the framework's, for what it keeps
 * (bridge/storage/snapshot.h), and a local protocol's, for HomeKit its keys, pairings
 * and setup information. Each is kept over reboots in two storage slots of its own: the
 * framework's are the two units of BOARD_AREA_RECORD (bridge/include/board_interface.h),
 * the protocol's the first two of BOARD_AREA_PROTOCOL, where all that a protocol keeps is, so
 * that a factory reset can clear it in any image (storage/flash_wipe.h). A domain says
 * which store is meant. Only an image built with BRIDGE_PROTOCOL_KVS=1 has the second.
 *
 * A whole store lives in RAM, as one packed arena, so a protocol's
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

#ifndef BRIDGE_PROTOCOL_KVS
#define BRIDGE_PROTOCOL_KVS 0
#endif
/* The units a store has, the first of its area. */
#define KVS_UNITS 2u
enum kvs_store {
    KVS_FRAMEWORK,
    KVS_PROTOCOL,
};
#define KVS_STORES (BRIDGE_PROTOCOL_KVS ? 2u : 1u)

/* An arena: entries of domain u8 | key u8 | length u16 (LE) | value. What
 * the framework learned is 1058 bytes with a server (bridge/storage/snapshot.h) and
 * with none at most 1269, the home set up with no server 1173 (bridge/coordinator/zone_config.h),
 * with the time zone rule 51 more (bridge/coordinator/schedule.h) and the integrations' key 20
 * (bridge/config/config_access.h), and the manual changes 243 (bridge/coordinator/manual.h).
 * HomeKit's 16
 * pairings of 70 bytes are 1184 with their headers, its setup information 428, the
 * hash of what it shows 8 and its configuration at most 75 (tests/host/test_hk_setup.c). HomeKit
 * beside a server has no RAM to spare, so the framework's arena is smaller there. It refuses a
 * store with more, which only a home with nearly all of this in use and set up with no server
 * leaves. */
#define KVS_ARENA_MAX 2768u
#if BRIDGE_PROTOCOL_KVS && !BRIDGE_COORDINATOR
#define KVS_ARENA 1664u
#else
#define KVS_ARENA KVS_ARENA_MAX
#endif
#define KVS_PROTOCOL_ARENA 1728u
#define KVS_VALUE_MAX      800u /* largest value: the zones set up with no server, 773 bytes */
#define KVS_SETTLE_MS      2000u
#define KVS_RETRY_MAX_MS   600000u

/* Record: magic u32 | version u16 | length u16 | seq u32 | arena | CRC-32,
 * little endian, in one 4 KB sector. */
/* Also tells HomeKit's units from another protocol's (storage/flash_wipe.h), so a second protocol
 * with a key-value store needs one of its own. */
#define KVS_MAGIC   0x31534B48u /* "HKS1" */
#define KVS_VERSION 1u
#define KVS_HDR     12u

/* --- Radio task ------------------------------------------------------------ */
struct kvs_boot_info {
    bool     flash;    /* the flash was read: changes will be written */
    bool     found;    /* a valid record was found */
    bool     too_long; /* the newest there is, by its header, does not fit in this image */
    uint32_t seq;      /* its seq */
    uint16_t used;     /* bytes of arena in use */
};
/* Once, after flash_boot(): loads the newest valid records if flash_ok, then
 * makes the stores ready. Without the flash they live in RAM only. */
void kvs_boot(bool flash_ok, struct kvs_boot_info info[KVS_STORES]);

/* A write is wanted and may start now. */
bool kvs_is_due(enum kvs_store s, uint32_t now_ms);

enum kvs_run_rc {
    KVS_WROTE,      /* the record was written and read back */
    KVS_SAME,       /* the newest record holds it already: nothing erased */
    KVS_CHANGED,    /* the arena changed during the write; it will be redone */
    KVS_FLASH_FAIL, /* erase, program or read-back failed; retried later */
};
/* Writes the arena into the older slot. *seq: the record's seq. */
enum kvs_run_rc kvs_run(enum kvs_store s, uint32_t now_ms, uint32_t *seq);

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
 * That is done for the protocol's store and then the framework's. A power cut
 * before a write is done leaves the old record, so the reset did not happen
 * there; after it, the kept record is the newest. */
#define KVS_RESET_DROP_MAX 4u
/* True when each kept record is written and its other slot erased. */
bool kvs_reset_finish(uint32_t now_ms);

/* --- Net task ---------------------------------------------------------------- */
/* Reading and changing the arena, which a protocol may do too, and the first
 * steps of a reset: bridge/include/bridge.h. */

/* The entry is there, len bytes long, and holds these n bytes at off. */
bool kvs_is_same(uint8_t domain, uint8_t key, size_t len, size_t off, const void *val, size_t n);

/* What was set until now is written at the next quiet moment, without waiting KVS_SETTLE_MS for
 * more. The caller limits how often. Returns a number for this state of the store. */
uint32_t kvs_hurry(enum kvs_store s);
/* The flash holds that state or a newer one, or there is no flash to wait for. */
bool kvs_is_written(enum kvs_store s, uint32_t state);

/* The flash holds what the arenas do. */
bool kvs_is_saved(void);
/* Bytes of arena in use. */
size_t kvs_used_get(enum kvs_store s);

#endif
