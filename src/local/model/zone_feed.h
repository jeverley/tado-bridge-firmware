#ifndef ZONE_FEED_H
#define ZONE_FEED_H

/* The local model fed from the traffic the bridge relays (docs/local-framework.md
 * "Beside a server"), whatever local protocol shows it. Nothing is sent: the
 * bridge reads the CoAP messages it passes between its devices and the server
 * anyway, and fills the model (src/local/model/zone_model.h). Hardware independent; net task,
 * called by src/session.c for each relayed message; host test tests/host/test_zone_feed.c.
 *
 * What is read (freedo docs/PROTOCOL.md, tado/tlv.go:260-380, freedo
 * 2f598cc) [D]:
 *   Uplinks, a device to the server, the device's address in the frame:
 *     d/<serial>/...        the device's kind from its serial: VA a valve,
 *                           RU the wall thermostat, SU the wireless sensor
 *                           (freedo tado/serial_learn.go:30-42, tlv.go:60)
 *     d/<serial>/sen        012d temperature (0.01 C), 012e the same before
 *                           the device's offset, 0135 humidity
 *                           (0.1 %), 0162 battery (mV); only what changed
 *                           (PROTOCOL.md "Delta reports")
 *     d/<serial>/err        01a3 the fault word (PROTOCOL.md:2137-2196)
 *     h/<home>/z/<N>/act    40a0 the zone's heat demand, 0-100, from the
 *                           zone's owner: the device is in zone N, and its
 *                           valve is open while the demand is above 0
 *                           (PROTOCOL.md:28-55, 1392-1415)
 *     h/<home>/z/<N>/overlay  PUT: a change on the device (the wheel), 6240
 *                           the overlay type, 6260 on or off, 6280 the
 *                           setpoint; DELETE: back to the schedule
 *                           (PROTOCOL.md:309-345)
 *     h/<home>/z/<N>/s      GET: its answer, a downlink, is the zone state
 *                           (PROTOCOL.md "Zone read path")
 *     d/<serial>/config     GET: its answer is the device's document, whose
 *                           015e records [role][zone] name its zone, 0 for
 *                           the hot water (PROTOCOL.md:28-31, 596-640,
 *                           1674-1700): every device of a zone has one, not
 *                           only its owner
 *   Downlinks, the server to a device, the device's address in the frame:
 *     z/s?id=<N>            PUT: the zone state the cloud writes to the
 *                           zone's owner, for every overlay, block change
 *                           and home or away switch (PROTOCOL.md:191-260,
 *                           1363-1366); 6020 is 2 for the hot water zone
 *     d/config              PUT: the whole document, as above
 *     the answers to the GETs above, by token.
 *   Also what the bridge must know to run the network with no server
 *   (src/local/model/local_learn.h): the home, the devices' documents, the wall
 *   thermostat's h/<home>/hvac/codes and h/<home>/c/<N>/config.
 *   Of both, whether offline schedules are on for a device
 *   (zone_feed_port_offline()).
 * The zone state: with 6240 = 0 the zone follows the schedule, on as 61e0
 * says and at 6200; with an overlay (6240 1-3) it is on as 6260 says and
 * at 6280 (PROTOCOL.md:1301-1320).
 *
 * Rooms take the name "Room <N>" until the bridge learns tado's names;
 * the Home app can rename them. */

#include "zone_model.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void zone_feed_reset(void);

/* A relayed uplink: ipv6 the device's link-local address, coap the CoAP
 * message. now_s is the net task's uptime in seconds. */
void zone_feed_uplink(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_s);
/* A downlink relayed to the device at ipv6. */
void zone_feed_downlink(const uint8_t ipv6[16], const uint8_t *coap, size_t len);

/* Port: the device list slot of the device with this interface
 * identifier, or -1 if it has none or was removed (src/devlist.h). */
int zone_feed_port_slot(const uint8_t iid[8]);
/* Port: whether the server has offline schedules on for this device (02b3
 * of its document, or its own GET h/<home>/z/<N>/sched, which it sends
 * only with them on). A device with them on fetches its zone's schedule through
 * the bridge (docs/local-framework.md "Schedules"). Called each time it is seen;
 * the bridge logs the first and each change. */
void zone_feed_port_offline(uint8_t dev, bool on);

/* --- Kept over a restart ------------------------------------------------------------
 * Each zone's kind (6020: 1 a room, 2 the hot water) and the hot water's
 * zone number, so that after a restart the hot water's owner is not taken
 * into a room and the hot water switch has its zone before the cloud's
 * next write (src/local/model/local_keep.h keeps them). The zones' blocks and
 * owners are not kept: a block from before a restart may be stale, and a
 * push must restate the zone as it is; the owner's next report or the
 * cloud's next write brings both again.
 *
 * A version byte, the hot water's zone (0 if none), then up to
 * ZONE_ROOMS_MAX + 1 pairs of zone and kind, the unused ones 0. */
#define ZONE_FEED_SAVE_VERSION 1u
#define ZONE_FEED_SAVE_LEN     (2u + 2u * (ZONE_ROOMS_MAX + 1u))
void zone_feed_save(uint8_t out[ZONE_FEED_SAVE_LEN]);
/* False, changing nothing, if it is not a record of this version or does
 * not hold together. A kind heard since the start is newer and stays. */
bool zone_feed_load(const uint8_t *in, size_t len);

/* --- Commands (docs/local-framework.md "Beside a server") ------------------------
 * A command goes to the zone's owner as a zone-plane push, CON PUT
 * z/s?lid=<N> with the zone's whole block and the change in it. A device
 * takes a lid= push as a change made on itself (PROTOCOL.md:1480-1486):
 * the owner sends its own PUT h/<home>/z/<N>/overlay to the cloud (DELETE
 * for 6240 = 0), which the bridge relays as any uplink, and pushes the
 * block to the zone's members. Nothing reaches the cloud in a device's
 * name that the device did not send itself.
 *
 * The block is the last one seen for the zone: the cloud's z/s?id=<N>
 * write, the answer to the owner's GET h/<home>/z/<N>/s, and the owner's
 * own overlay. The owner is the device the cloud writes the zone to, or
 * that reports the zone on the home plane (only the owner does,
 * PROTOCOL.md:1363-1366, 1410-1413). The push is built as the cloud
 * builds its writes (PROTOCOL.md:197-201): Uri-Port ffff, Content-Format
 * 42, a random token, the tags in the order 6160 6180 6020 61e0 [6200]
 * 6240 [6260] [6280] 62e0, with no 6440. It changes 6240 to 2 (manual),
 * as a turn of the wheel does, 6260 to on or off and 6280 to the setpoint
 * (none when off, PROTOCOL.md:352-357).
 *
 * The owner's answer (an ACK, by Message ID, or a response by token) is
 * the bridge's own and goes no further (zone_feed_answer()); a separate
 * response, a CON, gets the bridge's empty ACK.
 *
 * Without an answer the command is sent again, the same message, 10, 30, 70
 * and 150 s after the first (the radio link has given up by then), and
 * given up at 230 s. Only the newest command of a zone waits: a second one
 * takes the first one's place. A turn of the dial, or the server's own
 * write, is newer than a command that waits, and ends it. An answer of 5.03
 * says the device is reading its configuration: the command then goes again
 * as a new message. From the owner on, the devices see to the rest: it
 * passes the block to the others and repeats it itself. */

/* Sends the command (zone_model_port_command()). False, sending nothing, if
 * the zone has no known block or owner, or the port refused the push. */
bool zone_feed_command(uint8_t zone, enum zone_command what, int32_t value, uint32_t now_s);

/* --- The scheduled target, with no server (src/local/coordinator/coord_schedule.h) ----------
 * The part of a zone's state under a manual change: 61e0 and 6200. */
struct zone_feed_program {
    bool    on;
    bool    c100_known;
    int16_t c100;
    bool    manual;  /* a manual change stands over it */
    uint8_t changes; /* counts the manual changes, wherever they were made */
    bool    settled; /* it is what the owner holds: no command waits, none was lost */
};
/* Zone 0 is the hot water. False if the zone's state is not known. */
bool zone_feed_program_get(uint8_t zone, struct zone_feed_program *p);
/* Writes it to the zone's owner as the cloud writes a block change, PUT
 * z/s?id=<N> with 6160 = 1 (home) and no 6440 (PROTOCOL.md:267-271): the
 * whole block, so a manual change is restated as it stands, or with resume
 * ends, 6240 = 0. While off, 6200 stays as it was. Sent again as a command
 * is. False, sending nothing, as zone_feed_command(). */
bool zone_feed_program_set(uint8_t zone, bool on, int16_t c100, bool resume, uint32_t now_s);

/* An uplink before it is relayed: true if it answers one of the bridge's
 * pushes, which is then not relayed. */
bool zone_feed_answer(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_s);

/* --- What the devices push to the bridge ---------------------------------------
 * Each device of a zone also pushes every change to the bridge itself
 * (src/zone.h), which only acknowledges it: PUT z/s?lid=<N>, the zone's
 * whole block, and PUT z/p?lid=<N>, its temperature (4060) and demand
 * (40a0). They are read here, from the zone's owner alone: another
 * device's can be an older block it still holds (PROTOCOL.md:1473-1479).
 * While a command waits for its answer, a block of the owner's without it
 * is such an older one too. */
void zone_feed_push(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_s);

/* Every pass of the net task's loop: sends the commands again that are due.
 * With ask, as there is no server whose answers would tell, it also reads a
 * zone's state from its owner, GET z/s?lid=<N>, as the zone's other devices
 * do (PROTOCOL.md:1420-1422), when the bridge does not know it: after a
 * start, or after a command was given up. One zone at a time, three tries a
 * minute apart, then hourly. */
void zone_feed_poll(uint32_t now_s, bool ask);

/* --- Zones set up here (src/local/coordinator/coord_zones.h) --------------------------
 * The devices, a bit per slot, whose zone and role the bridge decides: until
 * a device has read them it still reports as its old zone's, which then
 * moves nothing in the model. */
void zone_feed_placed(uint64_t devs);
/* A zone's state as its owner's read gets it (PROTOCOL.md:1285-1300); 0 if
 * it is not known. */
#define ZONE_FEED_BLOCK_MAX 48u
size_t zone_feed_block(uint8_t zone, uint8_t out[ZONE_FEED_BLOCK_MAX]);
/* A new zone's: a room, on, at 20 C. False if the number is the hot
 * water's or there is no space. */
bool zone_feed_block_new(uint8_t zone);
/* The hot water's zone, 0 on the air (PROTOCOL.md:376), as its number here:
 * 0 means none. */
#define ZONE_FEED_HOT_WATER (ZONE_NUM_MAX + 1u)
void zone_feed_block_drop(uint8_t zone);

/* For the log, since the start. */
struct zone_feed_counts {
    uint32_t pushes;   /* of an owner, read */
    uint32_t resent;   /* commands sent again */
    uint32_t given_up; /* commands never answered, or refused */
    uint32_t asked;    /* zone states asked for */
    uint32_t told;     /* ... and answered with one */
};
const struct zone_feed_counts *zone_feed_counts(void);

/* Ports. The interface identifier of the device in this slot, false if it
 * has none or was removed. */
bool zone_feed_port_iid(uint8_t slot, uint8_t iid[8]);
/* Sends a CoAP message to the device as the bridge's own downlink
 * (src/relay.h relay_downlink(): a request from port 4005 to 5683, an
 * answer back to the ports of the device's last datagram); false if
 * refused. */
bool zone_feed_port_send(const uint8_t iid[8], const uint8_t *coap, size_t len);
/* Random bytes for the Message ID and the token. */
void zone_feed_port_random(uint8_t *out, size_t n);

#endif
