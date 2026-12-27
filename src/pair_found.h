#ifndef PAIR_FOUND_H
#define PAIR_FOUND_H

/* The devices that have just paired, from the radio task (src/link.c) to the
 * net task: with a server, src/server/joiner_report.h reports them; with
 * none, src/board/coord_port.c takes them in. Hardware independent
 * (tests/host/test_pair_found.c).
 *
 * Not kept across a restart, as the pairing window and its copy of the
 * network key are not. The slot is wiped once the report is done. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PAIR_FOUND_KEY_LEN 16u
/* One report: the device's address and, if the window still had it, the
 * network key it was handed. */
struct pair_found_report {
    uint8_t ipv6[16];
    uint8_t key[PAIR_FOUND_KEY_LEN];
    bool    has_key;
};

/* --- Queue, radio task (poster) to net task (sender) ------------------------ */
/* Single producer, single consumer, no lock and no critical section: the
 * radio task's ACK interrupt is never masked, and neither side waits. */
/* 8 since #62 (4 before, one named device): any device may pair in a
 * window, one after another (about 10 s apart at best [I]); a report
 * stays here until its first copy is answered (then it waits among the
 * second copies, below), longer while the session is down. 8 slots of 33
 * bytes. */
#define PAIR_FOUND_QUEUE 8u
_Static_assert((PAIR_FOUND_QUEUE & (PAIR_FOUND_QUEUE - 1u)) == 0u, "a power of two");

enum pair_found_post {
    PAIR_FOUND_QUEUED,
    PAIR_FOUND_ALREADY, /* the same address waits behind the report being sent */
    PAIR_FOUND_FULL,    /* refused, counted (pair_found_full_count()) */
};
/* Radio task. A device at ipv6 has paired; key: the network key it was
 * handed, or NULL if not known (the slot then has none). An address
 * already waiting is not queued twice; the report in flight does not
 * count, so a device that pairs again while its first report is being
 * sent is reported again. The caller wipes its copy of key. */
enum pair_found_post pair_found_post(const uint8_t ipv6[16], const uint8_t *key);
/* Net task. The oldest report, copied to r if that is not NULL: it stays
 * first until pair_found_pop(). The caller wipes r after use. */
bool pair_found_peek(struct pair_found_report *r);
/* Net task. Drops the oldest report and wipes its slot. */
void pair_found_pop(void);
/* Any task. Reports refused because the queue was full, since boot. */
uint32_t pair_found_full_count(void);

/* A report for the device at ipv6 waits for its first copy's send: in the
 * queue, the oldest one excepted if first_sent (its first copy is in
 * flight). While true, the device's uplinks are held back, so that its
 * auth request never reaches the server before its report. */
bool pair_found_unsent(const uint8_t ipv6[16], bool first_sent);

#endif
