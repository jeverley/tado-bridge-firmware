#ifndef BRIDGE_PORT_H
#define BRIDGE_PORT_H

/* What a board provides to the bridge framework (docs/bridge-framework.md):
 * these functions and nothing else. On this bridge they are in
 * src/board/port_flash.c, src/board/port.c, src/server/session.c (with no
 * server src/board/coord_port.c) and src/status/status_tcp.c.
 *
 * "The framework's task" is the one that calls all of bridge_network.h but its
 * flash part (net on the bridge); "the flash's task" calls that part (radio
 * on the bridge). They may be one. */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Storage: raw flash, in erase units of PORT_FLASH_UNIT bytes ------------- */
#define PORT_FLASH_UNIT 4096u
#define PORT_FLASH_XFER 64u
enum port_area {
    PORT_AREA_RECORD,    /* PORT_RECORD_UNITS: the key-value store */
    PORT_AREA_SCHEDULES, /* PORT_SCHEDULES_UNITS, with no server alone */
};
#define PORT_RECORD_UNITS    2u
#define PORT_SCHEDULES_UNITS 34u /* two for each of 16 zones and the hot water */
/* The flash's task only. open() comes before an erase or a program, close()
 * after; reads may come between them or outside. off counts from the start
 * of the area. A program is at most PORT_FLASH_XFER bytes, starts on a
 * multiple of it, and never writes a byte twice without an erase between.
 * An erased byte reads 0xFF. */
void port_flash_open(enum port_area a);
void port_flash_close(enum port_area a);
bool port_flash_read(enum port_area a, uint32_t off, uint8_t *dst, size_t n);
bool port_flash_program(enum port_area a, uint32_t off, const uint8_t *src, size_t n);
bool port_flash_erase(enum port_area a, unsigned unit);

/* --- Tasks ------------------------------------------------------------------- */
/* Between the two tasks, around copies of a few microseconds. Never nested. */
void port_lock(void);
void port_unlock(void);

/* --- The device list: slots 0 to 63, kept over a restart --------------------- */
struct port_device {
    uint8_t iid[8];    /* the interface identifier, its address in the network */
    uint8_t serial[8]; /* packed (model/device.h); all 0 if not known */
    bool    removed;   /* it has left the home */
    bool    gen;       /* flips each time the slot goes to another device */
};
/* False if the slot is empty or cannot be read. The framework's task. */
bool port_device_get(unsigned slot, struct port_device *out);
/* The device named its serial. It may be kept a moment later, or dropped if
 * the slot has gone to another device or there is no room for it now: the
 * framework gives it again with the device's next report. */
void port_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]);

/* --- Radio ------------------------------------------------------------------- */
/* Queues a CoAP message to a device, the framework's own or a server's: a
 * request goes from port 4005 to udp_port, 5683 if it is 0, and an answer back
 * to the ports of the device's last datagram. Only to a device of our own
 * network; false otherwise, or if the queue is full. */
#define PORT_SEND_MAX 1232u /* the longest len: what an IPv6 datagram carries */
bool port_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len);
/* Of cryptographic quality. */
void port_random_get(uint8_t *out, size_t n);

/* --- For people -------------------------------------------------------------- */
/* A line for the log, without its line end. Either task. It never holds a
 * serial, a key or the home's number. */
void port_log_write(const char *line);
/* What the status page says of the image (bridge/include/status_page.h). */
struct status_page_image;
void port_image_get(struct status_page_image *out);

#endif
