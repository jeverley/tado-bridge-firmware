#ifndef MEMBERS_H
#define MEMBERS_H

/* The devices of our network, against which every message to a device is
 * checked before it reaches the radio task's queue, with any server and with
 * none (owner decision 2, 2026-12-10, for tado mode, P8.1 stage 2, #46; owner
 * decision 2026-12-10 "relay filter" for tanoclo mode too; docs/boards/ib01/design.md
 * "Downlinks to our own network only"). Hardware independent, tested on the
 * host (tests/host/test_members.c, test_slots.c). bridge/core/relay.c has
 * the check.
 *
 * A device is one of ours while the board's device list holds it
 * (board_device_get(), src/devlist.h). It enters the list only with our
 * network key: by pairing, or by a message that opened under the key. The
 * list is kept over restarts. A removed device stays in it until its slot
 * goes to another. One that a full list has no place for is not ours: its
 * messages go to the server, but nothing is sent to it (owner, 2026-12-27).
 *
 * With a server, struct members keeps when each device was last heard, by its
 * slot in the list, for the neighbours the bridge reports
 * (src/server/report.h): the devices heard since the boot and in the last
 * hour. */

#include <stdbool.h>
#include <stdint.h>

/* As many as the relay keeps (RELAY_PEERS, the owner's 64 devices,
 * docs/history/any-device-plan.md); src/board/devices.c checks they agree. */
#define MEMBERS_MAX 64u

/* ipv6 is a device of ours (link-local, its identifier listed). */
bool members_has(const uint8_t ipv6[16]);

#if !defined BRIDGE_COORDINATOR || !BRIDGE_COORDINATOR
struct members {
    uint32_t heard_ms[MEMBERS_MAX];
    uint64_t neighbour; /* a bit for each slot */
    uint64_t gen;       /* the slot's generation then: under the other it is another device */
};

void members_init(struct members *s);

/* ipv6 was heard; one that is no neighbour stays none. */
void members_heard(struct members *s, const uint8_t ipv6[16], uint32_t now_ms);
/* The same, and a neighbour from now on; true if it was not one. */
bool members_heard_neighbour(struct members *s, const uint8_t ipv6[16], uint32_t now_ms);
/* A device not heard for max_ms, or whose slot has gone to another, is no
 * longer a neighbour; true if there was one. Called on every pass, so that a
 * slot cannot change hands twice in between. */
bool     members_expire(struct members *s, uint32_t max_ms, uint32_t now_ms);
unsigned members_neighbours(const struct members *s);
/* The interface identifier of the neighbour in slot i; false if none. */
bool members_neighbour_get(const struct members *s, unsigned i, uint8_t iid[8]);
#endif

#endif
