/* The tables that the full features need and no step uses yet (docs/matter.md,
 * "Budget"). They are here at their full size, and kept in the image though
 * nothing uses them, so that the image shows whether everything fits. The
 * tables in use have their full size already. */
#include "mt.h"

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
    KEEP(mt_events);
    KEEP(mt_event_number);
    KEEP(mt_schedule);
    KEEP(mt_app_window);
}
