#ifndef COORD_SCHEDULE_H
#define COORD_SCHEDULE_H

/* Schedules with no server (docs/schedules.md, step H7a): a schedule for each
 * zone, kept in the bridge and run by it.
 *
 * A zone's state has two parts: the scheduled target, and over it a manual
 * change (src/local/model/zone_feed.h). The schedule writes the first only. Every
 * second what the schedule says now is compared with what the zone's owner
 * holds, and written if it differs: a new block, an edited schedule, a clock
 * change and a block missed while the bridge was off are all that one case.
 * Nothing is written to flash for it. The schedules stay in the flash
 * (schedule_store.h) and are read when a block ends, and each half hour, as the
 * clock may change then; between, each zone's target is in RAM.
 *
 * Nothing is sent without the time, the time zone, or the zone's state from
 * its owner; nor while a command waits for the owner's answer. The same
 * target goes again after COORD_SCHEDULE_AGAIN_S at the earliest, whatever the
 * owner says it holds.
 *
 * When a manual change ends is not a fact of the devices but a choice, so
 * it is one setting for each zone here, above the local model's commands: at
 * the next block, or when it is changed. A manual change made after the
 * block began is never ended by it, nor any by midnight alone, when the day
 * goes on with the target of the evening before.
 *
 * Zones are numbered as the model does, 0 for the hot water.
 *
 * Net task only. Hardware independent; host test
 * tests/host/test_coord_schedule.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "local/local.h" /* the schedule's form: LOCAL_SCHEDULE_MAX */

enum coord_schedule_rc {
    COORD_SCHEDULE_OK,
    COORD_SCHEDULE_NO_ZONE,
    COORD_SCHEDULE_NO_SCHEDULE,
    COORD_SCHEDULE_INVALID,      /* not a schedule, or a target the zone cannot have */
    COORD_SCHEDULE_NO_TIME_ZONE, /* set it first: a home must not heat hours out */
    COORD_SCHEDULE_BUSY,         /* the flash is being read or written: ask again */
    COORD_SCHEDULE_NOT_KEPT,     /* the store refused it */
    COORD_SCHEDULE_NOT_SENT,     /* the zone's state or owner is not known, or the radio is busy */
};

/* --- Commands: what a local protocol reaches through src/local/local.h -------- */
/* Its write follows; coord_schedule_get() is COORD_SCHEDULE_BUSY until it is done, and
 * then says what the zone has. The schedule before stays if it fails. */
enum coord_schedule_rc coord_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n);
/* COORD_SCHEDULE_BUSY while it is fetched. */
enum coord_schedule_rc coord_schedule_get(uint8_t zone, uint8_t out[LOCAL_SCHEDULE_MAX], size_t *n);
/* The zone keeps the target it has. Its record goes as soon as it can. */
enum coord_schedule_rc coord_schedule_clear(uint8_t zone);
/* When a manual change ends: when it is changed, else at the next block,
 * which is what a zone with a new schedule has. */
enum coord_schedule_rc coord_schedule_until_changed(uint8_t zone, bool on);
/* COORD_SCHEDULE_BUSY until the zone's record was read after a start. */
enum coord_schedule_rc coord_schedule_until_changed_get(uint8_t zone, bool *on);
/* True once after a write of the zone's schedule was done or failed, the schedule
 * went, or the setting above changed. */
bool coord_schedule_take(uint8_t zone);
/* Ends the manual change now. */
enum coord_schedule_rc coord_schedule_resume(uint8_t zone, uint32_t now_ms);
/* The home's rule (coord_tz.h). */
enum coord_schedule_rc coord_schedule_time_zone(const char *rule, uint32_t now_ms);
bool                   coord_schedule_time_zone_known(void);
/* COORD_SCHEDULE_NO_TIME_ZONE, and an empty string, while none is set. */
enum coord_schedule_rc coord_schedule_time_zone_get(char out[LOCAL_TIME_ZONE_MAX]);
bool                   coord_schedule_time_zone_take(void); /* true once after it changed */

/* After coord_zones_boot(). */
void coord_schedule_boot(void);
/* Every pass of the net task's loop; unix_s NULL while the time is not
 * known. */
#define COORD_SCHEDULE_LOOK_MS 1000u
#define COORD_SCHEDULE_AGAIN_S 600u
void coord_schedule_poll(uint32_t now_ms, const uint32_t *unix_s);

/* For the log and the status page. */
struct coord_schedule_counts {
    unsigned schedules;
    uint32_t targets; /* written to zones, since the start */
    uint32_t failed;  /* flash reads and writes */
};
struct coord_schedule_counts coord_schedule_counts(void);

/* Port: writes the scheduled target to the zone's owner
 * (src/local/model/zone_feed.h zone_feed_program_set()), in images that may send. */
bool coord_schedule_port_write(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s);

/* --- Kept over a restart -----------------------------------------------------------
 * The schedules in their own records (schedule_store.h): zone u8 | flags u8 | the
 * schedule. The time zone as text with the local framework's keys
 * (src/local/model/local_kvs.h). A protocol's own reset leaves both alone; a
 * factory reset clears both. */
#define COORD_SCHEDULE_UNTIL_CHANGED 0x01u
#define COORD_SCHEDULE_TZ_KEY        0x04u /* in LOCAL_KEEP_DOMAIN */

#endif
