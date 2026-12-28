/* The listener on this board (docs/debug-log.md, part 1): in place of the radio's task it only
 * receives, on the channel of a home's own tado bridge. */
#ifndef LISTENER_H
#define LISTENER_H

#include "listen.h"

#include <stdbool.h>
#include <stdint.h>

/* The bridge's task. Reads the settings; true if the board is to listen until its next start. */
bool listener_start(void);
void listener_poll(uint32_t now_ms);

/* The radio's side: the task, on the radio's core, and its frames (listen_queue.c). */
void     listen_radio_start(void);
bool     listen_radio_is_receiving(void);
uint32_t listen_radio_lost_get(void); /* frames, about */

/* A frame that is in, with its time (esp_timer_get_time(), in ms). */
struct listen_frame {
    uint32_t at_ms;
    uint8_t  len;
    bool     crc_ok;
    uint8_t  b[MAC_FRAME_MAX + 1u]; /* one longer is damaged */
};
bool listen_radio_take(struct listen_frame *out);

/* For the receiver of the chip that the board has: listen_radio.c or listen_sx1262.c. */
void     listen_radio_run(void *arg); /* the task's body, never returns */
uint32_t listen_radio_ms(void);
void     listen_radio_put(const uint8_t *frame, size_t len, bool crc_ok);
void     listen_radio_lost_add(void);
void     listen_radio_receiving_set(bool on);

#endif
