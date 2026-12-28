/* The SX1262 radio of the ESP boards (docs/sx1262.md), set up for tado's radio format. Semtech's
 * driver (vendor/sx126x_driver) makes the chip's commands, and every one of them passes
 * sx126x_hal_write() or sx126x_hal_read() in sx1262.c, which sends only those it knows.
 *
 * So far it only receives: it has no function that sends, and those two refuse every command that
 * starts a transmission. One task uses it. Nothing here has run on a real chip. */
#ifndef SX1262_H
#define SX1262_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Resets the chip, sets it up and receives on `hz`. False if it does not answer or is not well: it
 * is then held in reset, where it can do nothing, until the next start. Takes about 20 ms. */
bool sx1262_start(uint32_t hz);
void sx1262_stop(void); /* holds it in reset */

/* To be asked after every use of the chip: one wrong bit on the wires makes "send" of "receive".
 * If it does anything but receive, or does not say, its reset pin stops it at once. */
bool sx1262_is_receiving(void);

/* What can be read of its settings is as it was set, and it reports no error. */
bool sx1262_is_well(void);

/* What happened. The chip forgets what is taken, which lets DIO1 go low. */
#define SX1262_SYNC      0x0008u /* a frame begins: its sync word is in */
#define SX1262_FRAME     0x0002u /* a frame is in, whole */
#define SX1262_CRC_WRONG 0x0040u /* and damaged */
bool sx1262_events_get(uint16_t *events);
bool sx1262_events_take(uint16_t *events);

/* The last frame that came in. The chip goes on receiving behind it, so its bytes stay for as long
 * as the next 256 bytes take, 40 ms at least. */
struct sx1262_frame {
    uint8_t len; /* 0..255, as the frame says itself */
    uint8_t at;  /* its place in the chip's buffer */
    int16_t dbm; /* the signal, on average */
};
bool sx1262_frame_get(struct sx1262_frame *out);
bool sx1262_frame_read(const struct sx1262_frame *f, unsigned from, uint8_t *out, size_t n);

bool sx1262_signal_get(int16_t *dbm); /* on the channel now */

/* The frequency as the chip was told, and as registers that no datasheet names give it back, both
 * in its own steps. Whether they do is to be found out (docs/sx1262.md, "The transmit guard"). */
bool sx1262_frequency_get(uint32_t *set, uint32_t *back);

/* --- What the board has for it, beside the bus of spi1.h ----------------------------------- */
void     sx1262_board_reset(bool on);
bool     sx1262_board_is_busy(void);     /* the pin BUSY */
void     sx1262_board_edges_start(void); /* the calling task is woken when DIO1 rises */
uint32_t sx1262_board_edge_us(void);     /* when it last did, by timebase_us() */
bool     sx1262_board_dio1_is_high(void);

#endif
