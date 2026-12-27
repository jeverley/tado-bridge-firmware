/* For the emulator: what the pretend chip did, in the log (pretend_chip.c). */
#ifndef PRETEND_CHIP_H
#define PRETEND_CHIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void pretend_chip_poll(void);

/* A frame on its air, as long as a real one takes, and a pause. */
void pretend_send(const uint8_t *mac, size_t len, bool crc_ok, unsigned pause_ms);

/* Its channel, and that nothing was sent. */
void pretend_chip_sent_log(const char *who);

/* pretend_network.c: another bridge and its valve, for the listener. The frames, and then what
 * became of them; true once that is said. */
void pretend_network_play(void);
bool pretend_network_poll(void);

#endif
