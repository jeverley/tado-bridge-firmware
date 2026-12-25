/* The tables that the full features need and step M1 does not use yet
 * (docs/matter.md, "Budget"). They are here at their full size, and kept in
 * the image though nothing uses them, so that the image shows whether
 * everything fits. The tables in use have their full size already: apps,
 * rules, connections, conversations, messages and reads. */
#include "mt.h"

/* What an app wants to be told of, and what it has been told. A change gets
 * a number (below), so that a subscription keeps one number and no list. */
struct mt_sub {
    struct mt_path paths[3]; /* the standard's least for each */
    uint32_t       id, told, told_at;
    uint16_t       least, most; /* seconds between two reports */
    uint8_t        session, app, n;
    bool           own_only, due, first;
    uint8_t        read; /* its place in mt_reads[] while a report goes out */
    uint16_t       exch;
};
struct mt_sub mt_subs[MT_SUBS];

/* Rooms, devices, hot water. A number is never used again, and a room or a
 * device that goes loses its line. */
#define ROOMS   16u /* BRIDGE_ZONES and BRIDGE_DEVICES of bridge.h */
#define DEVICES 64u
struct mt_place {
    uint16_t endpoint; /* 0: free */
    uint16_t who;      /* a room's number, or a part of the device's serial */
};
struct mt_place mt_places[ROOMS + DEVICES + 1u];
uint16_t        mt_next_endpoint;

/* When something of each place last changed: the number of the change. The
 * versions of the data come from the same numbers. */
uint32_t mt_changes[ROOMS + DEVICES + 1u + MT_ENDPOINTS];
uint32_t mt_change;

/* What happened, to be told once: the standard wants events of the bridge
 * itself (started, an app came or went, who changed the rules). */
uint8_t  mt_events[512];
uint64_t mt_event_number;

/* Writing a room's schedule or the rules in one go: what was sent so far.
 * The schedule is that of bridge.h, and is only one at a time. */
struct {
    uint8_t  days[7u * (2u + 3u * 12u)]; /* BRIDGE_SCHEDULE_MAX */
    uint8_t  week[7u * (2u + 3u * 12u)]; /* the one there is, to answer from */
    uint8_t  pending[84][5];             /* the changes as Matter has them */
    uint32_t until;
    uint16_t endpoint;
    uint8_t  session, n;
} mt_schedule;

/* The window that an app opens for another: its verifier comes from the app. */
struct {
    uint8_t  salt[32];
    uint32_t rounds;
    uint16_t discriminator;
    uint8_t  salt_n, app;
} mt_app_window;

/* Room names and labels as the apps wrote them are the framework's to keep. */

/* Without it the linker leaves out what nothing uses. */
#define KEEP(x) __asm volatile("" : : "r"(&(x)))
void mt_tables_keep(void) {
    KEEP(mt_subs);
    KEEP(mt_places);
    KEEP(mt_next_endpoint);
    KEEP(mt_changes);
    KEEP(mt_change);
    KEEP(mt_events);
    KEEP(mt_event_number);
    KEEP(mt_schedule);
    KEEP(mt_app_window);
}
