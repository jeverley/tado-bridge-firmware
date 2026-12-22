#ifndef LOCAL_KVS_H
#define LOCAL_KVS_H

/* The local framework's key-value store (docs/local-framework.md): what the
 * framework keeps (src/local/model/local_keep.h), and a local protocol's own
 * state, for HomeKit its keys, pairings and setup information. Kept over
 * reboots in two storage slots. On the bridge those are the record at FLASH_LOCAL_A / FLASH_LOCAL_B
 * (src/flash_layout.h), through src/local/model/kvs_flash.c; another board gives the slots its own
 * storage.
 *
 * The whole store lives in RAM, as one packed arena, so a protocol's
 * calls never wait for the flash. The radio task, which
 * owns SPI1 and so the flash, writes the arena out at a quiet moment, as it
 * writes the config ETag (src/etag.h):
 *
 *   radio task: local_kvs_boot() once after flash_boot(), then local_kvs_due()
 *               and local_kvs_run() at a quiet moment of its loop;
 *   net task:   local_kvs_ready() and the store operations. The net task is
 *               the only writer of the arena.
 *
 * Power cuts: a write erases the older slot, programs the record with its
 * CRC-32 last, and reads it back; until then the other slot is the newest
 * valid record. A change made while a write is under way leaves that write
 * without its CRC, so a record never mixes two states of the arena, and the
 * next write carries the change. What was set in the LOCAL_KVS_SETTLE_MS
 * before a power cut is lost: at worst a pairing that just finished, which
 * the controller then repeats [I].
 *
 * Wear: writes follow changes only (for HomeKit a pairing added or removed, a
 * failed setup attempt counted, the configuration number), and changes that
 * come within LOCAL_KVS_SETTLE_MS of each other share one write. A change
 * that was undone by then is not written, as the arena is compared with the
 * newest record before anything is erased. A write that fails is tried again
 * after LOCAL_KVS_SETTLE_MS, then after twice as long each time, up to
 * LOCAL_KVS_RETRY_MAX_MS. What the local framework learns has limits of its
 * own (src/local/model/local_keep.h). A protocol
 * must limit its own, so that a stranger on the network cannot wear the
 * sectors out.
 *
 * Hardware independent (tests/host/test_local_kvs.c): the slots through
 * the storage port below, the lock through local_kvs_port_lock(), no
 * logging. */

#include "local/local.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The arena: entries of domain u8 | key u8 | length u16 (LE) | value. 16
 * HomeKit pairings of 70 bytes are 1184 bytes with
 * their headers; the setup information 420; the configuration about 60;
 * what the local framework keeps 436 (src/local/model/local_keep.h); the zones set
 * up with no server 429 (src/local/coordinator/coord_zones.h). */
#define LOCAL_KVS_ARENA        2560u
#define LOCAL_KVS_VALUE_MAX    512u /* largest value: the setup information, 400 bytes */
#define LOCAL_KVS_SETTLE_MS    2000u
#define LOCAL_KVS_RETRY_MAX_MS 600000u

/* Record: magic u32 | version u16 | length u16 | seq u32 | arena | CRC-32,
 * little endian, in one 4 KB sector. */
#define LOCAL_KVS_MAGIC   0x31534B48u /* "HKS1" */
#define LOCAL_KVS_VERSION 1u
#define LOCAL_KVS_HDR     12u

/* --- Port ------------------------------------------------------------------ */
/* Storage: two slots, A (0) and B (1), each one erase unit of at least
 * LOCAL_KVS_HDR + LOCAL_KVS_ARENA + 4 bytes that reads as 0xFF once erased.
 * Programs come in chunks of at most LOCAL_KVS_XFER bytes that start on a
 * multiple of LOCAL_KVS_XFER within the slot, so a chunk never crosses a
 * page of the flash. open() comes before an erase or program and close()
 * after them; reads may come between them or outside. Radio task only. */
#define LOCAL_KVS_XFER 64u
void local_kvs_port_open(void);
void local_kvs_port_close(void);
bool local_kvs_port_read(unsigned slot, uint32_t off, uint8_t *dst, size_t n);
bool local_kvs_port_program(unsigned slot, uint32_t off, const uint8_t *src, size_t n);
bool local_kvs_port_erase(unsigned slot);
/* A short critical section around arena copies (both tasks). */
void local_kvs_port_lock(void);
void local_kvs_port_unlock(void);

/* --- Radio task ------------------------------------------------------------ */
struct local_kvs_boot_info {
    bool     flash; /* the flash was read: changes will be written */
    bool     found; /* a valid record was found */
    uint32_t seq;   /* its seq */
    uint16_t used;  /* bytes of arena in use */
};
/* Once, after flash_boot(): loads the newest valid record if flash_ok, then
 * makes the store ready. Without the flash the store lives in RAM only. */
void local_kvs_boot(bool flash_ok, struct local_kvs_boot_info *info);

/* A write is wanted and may start now. */
bool local_kvs_due(uint32_t now_ms);

enum local_kvs_run_rc {
    LOCAL_KVS_WROTE,      /* the record was written and read back */
    LOCAL_KVS_SAME,       /* the newest record holds it already: nothing erased */
    LOCAL_KVS_CHANGED,    /* the arena changed during the write; it will be redone */
    LOCAL_KVS_FLASH_FAIL, /* erase, program or read-back failed; retried later */
};
/* Writes the arena into the older slot. *seq: the record's seq. */
enum local_kvs_run_rc local_kvs_run(uint32_t now_ms, uint32_t *seq);

/* Factory reset, which keeps what the caller does not name (HomeKit's setup
 * information). In three steps,
 * so the net task stays the only writer of the arena:
 *
 *   radio task: local_kvs_reset_request() with the domains to drop;
 *   net task:   local_kvs_reset_apply() once local_kvs_reset_pending(): the
 *               domains go. The store refuses changes from the request on;
 *               if the net task does not answer, the radio task applies it
 *               instead, and only the task that claims it does;
 *   radio task: local_kvs_reset_finish() once local_kvs_reset_applied(): what is
 *               left is written into the older slot, then the other slot,
 *               which still holds the dropped keys, is erased.
 *
 * A power cut before the write is done leaves the old record, so the reset
 * did not happen; after it, the kept record is the newest. */
#define LOCAL_KVS_RESET_DROP_MAX 4u
/* True when the kept record is written and the other slot erased. */
bool local_kvs_reset_finish(uint32_t now_ms);

/* --- Net task ---------------------------------------------------------------- */
/* Reading and changing the arena, which a protocol may do too, and the first
 * steps of a reset: src/local/local.h. */

/* The flash holds what the arena does. */
bool local_kvs_saved(void);
/* Bytes of arena in use. */
size_t local_kvs_used(void);

#endif
