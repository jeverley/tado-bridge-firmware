#ifndef BRIDGE_INTERNAL_H
#define BRIDGE_INTERNAL_H

/* What the parts of the framework ask of the whole. For its own files alone. */

#include "bridge.h"

/* A line for board_log_write(). Either task. */
#define BRIDGE_LOG_MAX 192u
void bridge_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* The uptime at the last call of bridge_network.h with a time, in ms, and in
 * seconds, which do not start again when the ms do. A command comes with no
 * time of its own; polls come often enough. */
uint32_t bridge_ms_get(void);
uint32_t bridge_seconds_get(void);
/* now_ms is from a moment before last_ms, up to a minute: a caller may read
 * the uptime and be overtaken. Any other difference is time that passed. */
static inline bool bridge_is_older(uint32_t now_ms, uint32_t last_ms) {
    return now_ms != last_ms && last_ms - now_ms < 60000u;
}

/* What becomes of a command and of the schedules' own writes
 * (bridge/command.c). False if it could not be sent. */
bool command_send(uint8_t zone, enum bridge_command what, int32_t value);
bool command_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume);

#endif
