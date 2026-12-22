/* What becomes of a command (framework/include/local.h) and of the schedules' own
 * writes, by the image's settings (framework/include/framework.h).
 *
 * With FRAMEWORK_SEND a command goes to the zone's owner as a z/s?lid= push
 * (framework/messaging/exchange.h "Commands"). Until that has been tried on the
 * bench (docs/local-framework.md), images built without it log the command
 * and refuse it, so that no controller shows a change that never reached a
 * device. The schedules are then a dry run: their writes are logged and count
 * as done, as a refusal would only have them try again each second. */
#include "framework_internal.h"

#include "messaging/exchange.h"
#if FRAMEWORK_COORDINATOR
#include "coordinator/schedule.h"

bool framework_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume) {
    const bool sent =
        !FRAMEWORK_SEND || exchange_program_set(zone, on, c100, resume, framework_seconds_get());
    if (sent) { /* else it is tried again each second */
        framework_log("schedule: zone %u: %s, 0.01 C %d%s: %s",
                      (unsigned)zone,
                      on ? "on" : "off",
                      (int)c100,
                      resume ? ", ending the manual change" : "",
                      FRAMEWORK_SEND ? "written to the zone's owner"
                                     : "not sent (built with LOCAL_SEND=0)");
    }
    return sent;
}
#endif

bool framework_command_send(uint8_t zone, enum local_command what, int32_t value) {
#if FRAMEWORK_SEND
    if (what == LOCAL_COMMAND_RESUME) {
#if FRAMEWORK_COORDINATOR
        return schedule_resume(zone, framework_ms_get()) == SCHEDULE_OK;
#else
        return false; /* the server has the schedule */
#endif
    }
    bool sent = exchange_command_send(zone, what, value, framework_seconds_get());
    framework_log("local: zone %u: command %u value %ld: %s",
                  (unsigned)zone,
                  (unsigned)what,
                  (long)value,
                  sent ? "pushed to the zone's owner"
                       : "not sent (no zone state or owner known yet, or the radio queue is full)");
    return sent;
#else
    framework_log("local: zone %u: command %u value %ld refused (built with LOCAL_SEND=0)",
                  (unsigned)zone,
                  (unsigned)what,
                  (long)value);
    return false;
#endif
}
