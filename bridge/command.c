/* What becomes of a command (bridge/include/bridge.h) and of the schedules' own
 * writes, by the image's settings (bridge/include/bridge_network.h).
 *
 * With BRIDGE_SEND a command goes to the zone's owner as a z/s?lid= push
 * (bridge/messaging/exchange.h "Commands"). Until that has been tried on the
 * bench (docs/bridge.md), images built without it log the command
 * and refuse it, so that no controller shows a change that never reached a
 * device. The schedules are then a dry run: their writes are logged and count
 * as done, as a refusal would only have them try again each second. */
#include "bridge_internal.h"

#include "messaging/exchange.h"
#if BRIDGE_COORDINATOR
#include "coordinator/schedule.h"

bool command_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume) {
    const bool sent =
        !BRIDGE_SEND || exchange_program_set(zone, on, c100, resume, bridge_seconds_get());
    if (sent) { /* else it is tried again each second */
        bridge_log("schedule: zone %u: %s, 0.01 C %d%s: %s",
                   (unsigned)zone,
                   on ? "on" : "off",
                   (int)c100,
                   resume ? ", ending the manual change" : "",
                   BRIDGE_SEND ? "written to the zone's owner"
                               : "not sent (built with BRIDGE_SEND=0)");
    }
    return sent;
}
#endif

bool command_send(uint8_t zone, enum bridge_command what, int32_t value) {
#if BRIDGE_SEND
    if (what == BRIDGE_COMMAND_RESUME) {
#if BRIDGE_COORDINATOR
        return schedule_resume(zone, bridge_ms_get()) == SCHEDULE_OK;
#else
        return false; /* the server has the schedule */
#endif
    }
    bool sent = exchange_command_send(zone, what, value, bridge_seconds_get());
    bridge_log("bridge: zone %u: command %u value %ld: %s",
               (unsigned)zone,
               (unsigned)what,
               (long)value,
               sent ? "pushed to the zone's owner"
                    : "not sent (no zone state or owner known yet, or the radio queue is full)");
    return sent;
#else
    bridge_log("bridge: zone %u: command %u value %ld refused (built with BRIDGE_SEND=0)",
               (unsigned)zone,
               (unsigned)what,
               (long)value);
    return false;
#endif
}
