#ifndef FRAMEWORK_INTERNAL_H
#define FRAMEWORK_INTERNAL_H

/* What the parts of the framework ask of the whole. For its own files alone. */

#include "local.h"

/* A line for port_log_write(). Either task. */
#define FRAMEWORK_LOG_MAX 192u
void framework_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* The uptime at the last call of framework.h with a time, in ms, and in
 * seconds, which do not start again when the ms do. A command comes with no
 * time of its own; polls come often enough. */
uint32_t framework_ms_get(void);
uint32_t framework_seconds_get(void);
/* now_ms is from a moment before last_ms, up to a minute: a caller may read
 * the uptime and be overtaken. Any other difference is time that passed. */
static inline bool framework_is_older(uint32_t now_ms, uint32_t last_ms) {
    return now_ms != last_ms && last_ms - now_ms < 60000u;
}

/* What becomes of a command and of the schedules' own writes
 * (framework/command.c). False if it could not be sent. */
bool framework_command_send(uint8_t zone, enum local_command what, int32_t value);
bool framework_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume);

#endif
