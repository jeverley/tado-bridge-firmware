/* The tables that the full features need and no step uses yet (docs/matter.md,
 * "Budget"). They are here at their full size, and kept in the image though
 * nothing uses them, so that the image shows whether everything fits. The
 * tables in use have their full size already. */
#include "mt.h"

/* What happened, to be told once: the standard wants events of the bridge
 * itself (started, an app came or went, who changed the rules). */
uint8_t  mt_events[512];
uint64_t mt_event_number;

/* Step M6 needs its size, for a schedule. The rules use a part of it. */
struct mt_list mt_list;

/* Until when a schedule may be sent, and for which room: step M6. */
struct {
    uint32_t until;
    uint16_t endpoint;
} mt_schedule;

/* Room names and labels as the apps wrote them are the framework's to keep. */

/* Without it the linker leaves out what nothing uses. */
#define KEEP(x) __asm volatile("" : : "r"(&(x)))
void mt_tables_keep(void) {
    KEEP(mt_events);
    KEEP(mt_event_number);
    KEEP(mt_schedule);
}
