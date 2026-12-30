#ifndef MANUAL_H
#define MANUAL_H

/* When a manual change ends, with no server (docs/integration-api.md, "Step 4: targets and modes").
 *
 * The devices do not know when one ends. So each is watched here, wherever it was made: at a dial,
 * by an app or a program. It ends at the schedule's next change, after a duration, or never, which
 * is until somebody changes it. It can bring its own end (bridge_command_ends_send()), or has the
 * zone's default, which is kept with the schedule (schedule_ends_get()). With no schedule that is
 * never.
 *
 * The schedule itself ends one at its next change (coordinator/schedule.c). Here is the duration.
 * No block of the schedule ends such a change. When it is over the zone follows its schedule. But
 * one that was off by hand is off again, unless a block would have ended that meanwhile, and with
 * no schedule it is as it was before. That is sent until the device has it.
 *
 * A restart ends none. The changes with a duration or an end of their own are kept, a duration with
 * the moment when it is over, and are compared with what the device then says. Until the time is
 * known a duration counts anew. A change that is not known has the zone's default, a duration from
 * then on.
 *
 * Net task only. Hardware independent; host test tests/host/test_manual.c. */

#include "bridge.h"

struct exchange_program; /* messaging/exchange.h */

/* After schedule_boot(). */
void manual_boot(void);
/* Every pass of the net task's loop, after schedule_poll(); unix_s NULL while the time is not
 * known. */
#define MANUAL_LOOK_MS 1000u
void manual_poll(uint32_t now_ms, const uint32_t *unix_s);

/* --- For bridge/command.c ------------------------------------------------------------ */
/* Before a command goes out: what the zone is on until then. */
void manual_command_before(uint8_t zone);
/* A manual change went out. ends as for bridge_command_ends_send(). */
void manual_command_sent(uint8_t zone, uint32_t ends, uint32_t now_ms);
/* Its schedule was asked for, and went out. */
void manual_resumed(uint8_t zone, uint32_t now_ms);

/* --- For coordinator/schedule.c ------------------------------------------------------- */
/* A block began. Whether it ends the manual change that the zone is on. */
bool manual_block_began(uint8_t zone);
/* A duration that is over: its device is still on that change, or has not said otherwise. */
bool manual_is_over(uint8_t zone, const struct exchange_program *p);
/* The change has an end of its own, so the zone's default does not count. */
bool manual_is_own(uint8_t zone);

/* --- For a local protocol, through bridge/include/bridge.h ----------------------------- */
bool manual_get(uint8_t zone, struct bridge_manual *m);
bool manual_end(uint8_t zone, uint32_t now_ms);

/* --- Kept over a restart ------------------------------------------------------------------
 * With the framework's keys (bridge/storage/kvs.h): version u8, and for each zone with a change
 * that has a duration or an end of its own
 *   zone u8 | flags u8 | what it set i16 | what was before i16, both 0.01 C | the duration u32 |
 * when it is over u32, UTC; little endian. */
#define MANUAL_KEY      0x08u /* in BRIDGE_KVS_DOMAIN_FRAMEWORK */
#define MANUAL_VERSION  1u
#define MANUAL_ENTRY    14u
#define MANUAL_SAVE_MAX (1u + (BRIDGE_ZONES_MAX + 1u) * MANUAL_ENTRY)
/* So many can begin in a row and be kept, and then one each MANUAL_TURN_MS: each is written to the
 * flash. The others work too, and are not known after a restart. */
#define MANUAL_IN_A_ROW 20u
#define MANUAL_TURN_MS  600000u

#endif
