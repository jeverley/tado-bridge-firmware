#ifndef SCHEDULE_H
#define SCHEDULE_H

/* Schedules with no server (docs/schedules.md, step H7a): a schedule for each
 * zone, kept in the bridge and run by it.
 *
 * A zone's state has two parts: the scheduled target, and over it a manual
 * change (bridge/messaging/exchange.h). The schedule writes the first only. Every
 * second what the schedule says now is compared with what the zone's owner
 * holds, and written if it differs: a new block, an edited schedule, a clock
 * change and a block missed while the bridge was off are all that one case.
 * Nothing is written to flash for it. The schedules stay in the flash
 * (storage/schedule_store.h) and are read when a block ends, and each half hour, as the
 * clock may change then; between, each zone's target is in RAM.
 *
 * Nothing is sent without the time, the time zone, or the zone's state from
 * its owner; nor while a command waits for the owner's answer. The same
 * target goes again after SCHEDULE_AGAIN_S at the earliest, whatever the
 * owner says it holds.
 *
 * When a manual change ends is not something a device reports but a choice. The
 * zone's default is kept with its schedule: at the next block, after a duration, or never.
 * Which one counts for a change, and the duration, is coordinator/manual.h's. A manual change
 * made after the block began is never ended by it, nor any by midnight alone, when the day
 * goes on with the target of the evening before.
 *
 * Zones are numbered as the model does, 0 for the hot water.
 *
 * Net task only. Hardware independent; host test
 * tests/host/test_schedule.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h" /* the schedule's form: BRIDGE_SCHEDULE_MAX */

enum schedule_rc {
    SCHEDULE_OK,
    SCHEDULE_NO_ZONE,
    SCHEDULE_NO_SCHEDULE,
    SCHEDULE_INVALID,      /* not a schedule, or a target the zone cannot have */
    SCHEDULE_NO_TIME_ZONE, /* set it first: a home must not heat hours out */
    SCHEDULE_BUSY,         /* the flash is being read or written: ask again */
    SCHEDULE_NOT_KEPT,     /* the store refused it */
    SCHEDULE_NOT_SENT,     /* the zone's state or owner is not known, or the radio is busy */
};

/* --- Commands: what a local protocol reaches through bridge/include/bridge.h -------- */
/* Its write follows; schedule_get() is SCHEDULE_BUSY until it is done, and
 * then says what the zone has. The schedule before stays if it fails. */
enum schedule_rc schedule_set(uint8_t zone, const uint8_t *schedule, size_t n);
/* SCHEDULE_BUSY while it is fetched. */
enum schedule_rc schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n);
/* The zone keeps the target it has. Its record goes as soon as it can. */
enum schedule_rc schedule_clear(uint8_t zone);
/* The zone's default for when a manual change ends: BRIDGE_ENDS_NEXT, which is what a new schedule
 * has, BRIDGE_ENDS_NEVER, or a duration in seconds. */
enum schedule_rc schedule_ends_set(uint8_t zone, uint32_t ends);
/* SCHEDULE_BUSY until the zone's record was read after a start. */
enum schedule_rc schedule_ends_get(uint8_t zone, uint32_t *ends);
/* True once after a write of the zone's schedule was done or failed, the schedule
 * went, or the setting above changed. */
bool schedule_changes_take(uint8_t zone);
/* A block began that is to end the manual change, and the zone's owner does not have it yet. */
bool schedule_is_due(uint8_t zone);
/* The manual change is over: it ends as with a block that began. first: not one that goes on. For
 * coordinator/manual.c. */
void schedule_manual_end(uint8_t zone, bool first);
/* Ends the manual change now. */
enum schedule_rc schedule_resume(uint8_t zone, uint32_t now_ms);
/* The home's rule (coordinator/time_zone.h). */
enum schedule_rc schedule_time_zone_set(const char *rule, uint32_t now_ms);
bool             schedule_time_zone_is_known(void);
/* SCHEDULE_NO_TIME_ZONE, and an empty string, while none is set. */
enum schedule_rc schedule_time_zone_get(char out[BRIDGE_TIME_ZONE_MAX]);
bool             schedule_time_zone_changes_take(void); /* true once after it changed */
/* The time there; false while no rule is set. */
bool schedule_local_get(uint32_t unix_s, uint8_t *day, uint16_t *minute);

/* After zone_config_boot(). */
void schedule_boot(void);
/* Every pass of the net task's loop; unix_s NULL while the time is not
 * known. */
#define SCHEDULE_LOOK_MS 1000u
#define SCHEDULE_AGAIN_S 600u
void schedule_poll(uint32_t now_ms, const uint32_t *unix_s);

/* For the log and the status page. */
struct schedule_counts {
    unsigned schedules;
    uint32_t targets; /* written, or due in a dry run, since the start */
    uint32_t failed;  /* flash reads and writes */
};
struct schedule_counts schedule_counts(void);

/* --- Kept over a restart -----------------------------------------------------------
 * The schedules in their own records (storage/schedule_store.h): zone u8 | flags u8 |
 * with SCHEDULE_DURATION its minutes u16 LE | the schedule. The time zone as text with the bridge
 * framework's keys (bridge/storage/kvs.h). A protocol's own reset leaves both alone; a factory
 * reset clears both. */
#define SCHEDULE_NEVER    0x01u /* the default of these two: at the next block */
#define SCHEDULE_DURATION 0x02u
#define SCHEDULE_TZ_KEY   0x04u /* in BRIDGE_KVS_DOMAIN_FRAMEWORK */

#endif
