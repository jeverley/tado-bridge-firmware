#ifndef BOARD_INTERFACE_H
#define BOARD_INTERFACE_H

/* The board: the hardware and the firmware on it. These functions are all that
 * the bridge framework (docs/bridge-framework.md) needs from it, and what
 * another board has to bring (docs/bridge-interfaces.md). A server's
 * connection has its own interfaces, bridge_server.h and bridge_manage.h. On
 * this bridge they are in src/board/. An image provides those that its parts
 * use.
 *
 * "The framework's task" is the one that calls all of bridge_network.h but its
 * flash part, and runs the server's connection (net on the bridge); "the
 * flash's task" calls that part (radio on the bridge). They may be one. Unless
 * a function says otherwise it is called from the framework's task. None
 * waits: what takes time is asked for with one function and collected with
 * another. */

#include "bridge_manage.h" /* what pairing and updates can end in, the bridge itself */
#include "bridge_server.h" /* a new device, the identity's states */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* === For the core, which every image has ======================================= */

/* --- Devices' messages -------------------------------------------------------- */
/* Queues a CoAP message to a device, the framework's own or a server's: a
 * request goes from port 4005 to udp_port, 5683 if it is 0, and an answer back
 * to the ports of the device's last datagram. iid: the device's interface
 * identifier, the last 8 bytes of its address. The core has made sure that it
 * is one of the home's, and alone calls this. False if it is too long or the
 * queue is full. */
#define BOARD_SEND_MAX 1232u /* the longest len: what an IPv6 datagram carries */
bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len);
/* The oldest message from a device, false if there is none. It opened under
 * our network key. It stays the oldest until it is popped; coap stays in place
 * until the next peek. The board lists the device about when it hands over its
 * first message: at once where the radio task goes before the net task, within
 * microseconds on two cores. An answer that comes before that is refused, and
 * a device that waits for one asks again. */
struct board_uplink {
    uint8_t        ipv6[16]; /* the device's link-local address */
    uint16_t       udp_port; /* the one it sent from */
    const uint8_t *coap;     /* BOARD_SEND_MAX bytes at most */
    size_t         len;
};
bool board_uplink_peek(struct board_uplink *out);
void board_uplink_pop(void);

/* --- Devices ------------------------------------------------------------------- */
/* The device list: slots 0 to 63, kept over a restart. */
struct board_device {
    uint8_t iid[8];    /* the interface identifier, its address in the network */
    uint8_t serial[8]; /* packed (model/device.h); all 0 if not known */
    bool    removed;   /* it has left the home */
    bool    gen;       /* flips each time the slot goes to another device */
};
/* It can be read, from now on. */
bool board_devices_is_ready(void);
/* The list is that of the bridge's own network. False with no network, or
 * when it could not be loaded at this start: the list is then empty, which
 * does not mean that the devices left. */
bool board_network_is_active(void);
/* False if the slot is empty or cannot be read. */
bool board_device_get(unsigned slot, struct board_device *out);

/* --- New devices -------------------------------------------------------------- */
/* As bridge_server.h has them. A device is here before any message of its own
 * can be peeked. */
bool board_joiner_peek(struct bridge_joiner *out);
void board_joiner_pop(void);
bool board_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest);

/* --- Pairing window ----------------------------------------------------------- */
/* As bridge_manage.h has them, but for one request at a time and without its
 * tickets, which the core keeps. */
bool board_pairing_request(bool open, uint32_t secs);
bool board_pairing_withdraw(void);
bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs);
bool board_pairing_is_open(void);

/* --- Identity and network key -------------------------------------------------- */
/* As bridge_server.h has them. */
enum bridge_identity_state board_identity_get(const struct store_id **out);
bool                       board_network_key_get(uint8_t out[BRIDGE_KEY_LEN]);

/* --- Updates --------------------------------------------------------------------- */
/* The same, for one block at a time. */
bool   board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in);
bool   board_update_is_busy(void);
bool   board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap);
void   board_update_cancel(void);
size_t board_update_status_get(char *out, size_t cap);

/* --- The board itself ------------------------------------------------------------ */
/* The serial, uptime and images (bridge_manage.h). */
void board_info_get(struct bridge_info *out);
/* At the radio's next quiet moment, so that no flash write is cut short. */
void board_restart(void);
/* The light that shows the server's connection. */
void board_light_set(bool on);
/* A line for the log, without its line end. Either task. It never holds a
 * serial, a key or the home's number. */
void board_log_write(const char *line);
/* Memory for a buffer that is needed only now and then: n bytes, not cleared,
 * or NULL if the bridge needs what is left for itself. */
void *board_memory_borrow(size_t n);
void  board_memory_give_back(void *p);

/* === For the config page alone, with no server ==================================== */
void board_sha256_get(const uint8_t *p, size_t n, uint8_t out[32]);

/* === For the framework's model of the home alone ================================= */

/* --- Storage: raw flash, in erase units of BOARD_FLASH_UNIT bytes --------------- */
#define BOARD_FLASH_UNIT 4096u
#define BOARD_FLASH_XFER 64u
enum board_area {
    BOARD_AREA_RECORD,    /* BOARD_RECORD_UNITS: what the framework learned */
    BOARD_AREA_SCHEDULES, /* BOARD_SCHEDULES_UNITS, with no server alone */
    BOARD_AREA_PROTOCOL,  /* BOARD_PROTOCOL_UNITS: all that a local protocol keeps. Every image can
                             erase it, for a factory reset */
};
#define BOARD_RECORD_UNITS    2u
#define BOARD_SCHEDULES_UNITS 34u /* two for each of 16 zones and the hot water */
/* Shared, as an image has one protocol at most: it uses two for each of 16 records
 * (bridge_records.h), or the first two for a key-value store (bridge.h "Keep"). */
#define BOARD_PROTOCOL_UNITS 32u
/* The flash's task only. open() comes before an erase or a program, close()
 * after; reads may come between them or outside. off counts from the start
 * of the area. A program is at most BOARD_FLASH_XFER bytes, starts on a
 * multiple of it, and never writes a byte twice without an erase between.
 * An erased byte reads 0xFF. */
void board_flash_open(enum board_area a);
void board_flash_close(enum board_area a);
bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n);
bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n);
bool board_flash_erase(enum board_area a, unsigned unit);
/* The bridge will not go back to the image before this one by itself: no update is on trial. False
 * while that is not known. Only for an image with a local protocol. */
bool board_image_is_confirmed(void);

/* --- Tasks ------------------------------------------------------------------------ */
/* Between the two tasks, around copies of a few microseconds. Never nested. */
void board_lock(void);
void board_unlock(void);

/* --- Devices ---------------------------------------------------------------------- */
/* The device named its serial. It may be kept a moment later, or dropped if
 * the slot has gone to another device or there is no room for it now: the
 * framework gives it again with the device's next report. */
void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]);
/* Of cryptographic quality. */
void board_random_get(uint8_t *out, size_t n);

/* === For the coordinator, with no server ======================================= */

/* The owner removes the device. Its slot reads as removed soon after and stays
 * its own: it gets it back if it pairs again. The slot goes to a new device,
 * the one removed longest ago first, only when no other is free. False if it
 * cannot be taken now: ask again. */
bool board_device_remove(const uint8_t iid[8]);

#endif
