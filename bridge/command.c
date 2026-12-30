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
#include "coordinator/manual.h"
#include "coordinator/schedule.h"

static uint32_t ends_own = BRIDGE_ENDS_DEFAULT; /* bridge_command_ends_send()'s */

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
        if (schedule_resume(zone, bridge_ms_get()) != SCHEDULE_OK) {
            return false;
        }
        manual_resumed(zone, bridge_ms_get());
        return true;
#else
        return false; /* the server has the schedule */
#endif
    }
#if BRIDGE_COORDINATOR
    manual_command_before(zone);
    /* One with a duration or an end of its own is written to the flash first. */
    const unsigned how = (manual_is_kept(zone, ends_own) ? EXCHANGE_KEEP_BACK : 0u)
                         | (manual_ends_itself(zone, ends_own) ? EXCHANGE_TIMED : 0u);
    const bool sent = exchange_command_send(zone, what, value, how, bridge_seconds_get());
    if (sent && !manual_command_sent(zone, ends_own, bridge_ms_get())) {
        exchange_command_go(zone, bridge_seconds_get());
    }
#else
    const bool sent = exchange_command_send(zone, what, value, 0, bridge_seconds_get());
#endif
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

bool bridge_command_ends_send(uint8_t             zone,
                              enum bridge_command what,
                              int32_t             value,
                              uint32_t            ends) {
#if BRIDGE_COORDINATOR
    uint32_t unused;
    if (ends == BRIDGE_ENDS_NEXT) {
        const enum schedule_rc rc = schedule_ends_get(zone, &unused);
        if (rc == SCHEDULE_NO_SCHEDULE || rc == SCHEDULE_NO_ZONE) {
            return false;
        }
    }
    ends_own      = ends;
    const bool ok = bridge_command_send(zone, what, value);
    ends_own      = BRIDGE_ENDS_DEFAULT;
    return ok;
#else
    return ends == BRIDGE_ENDS_DEFAULT && bridge_command_send(zone, what, value);
#endif
}

bool bridge_manual_end(uint8_t zone) {
#if BRIDGE_COORDINATOR && BRIDGE_SEND
    return manual_end(zone, bridge_ms_get());
#else
    (void)zone;
    return false;
#endif
}
