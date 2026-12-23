#ifndef BOARD_INTERFACE_H
#define BOARD_INTERFACE_H

/* The board: the hardware and the firmware on it. These functions are all that
 * the bridge framework (docs/bridge-framework.md) and a server's connection
 * (src/server/) need from it, and what another board has to bring
 * (docs/bridge-interfaces.md). On this bridge they are in src/board/ and
 * src/status/status_tcp.c. An image provides those that its parts use.
 *
 * "The framework's task" is the one that calls all of bridge_network.h but its
 * flash part, and runs the server's connection (net on the bridge); "the
 * flash's task" calls that part (radio on the bridge). They may be one. Unless
 * a function says otherwise it is called from the framework's task. None
 * waits: what takes time is asked for with one function and collected with
 * another. */

#include "bridge_manage.h" /* what pairing and updates can end in */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* === For every image with a server, and for the framework ====================== */

/* --- Devices' messages -------------------------------------------------------- */
/* Queues a CoAP message to a device, the framework's own or a server's: a
 * request goes from port 4005 to udp_port, 5683 if it is 0, and an answer back
 * to the ports of the device's last datagram. iid: the device's interface
 * identifier, the last 8 bytes of its address. Only to a device of our own
 * network; false otherwise, if it is too long or if the queue is full. */
#define BOARD_SEND_MAX 1232u /* the longest len: what an IPv6 datagram carries */
bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len);
/* The oldest message from a device, in the server's frame (relay.h), and its
 * length: 0 if there is none. It stays the oldest until it is popped. */
size_t board_uplink_peek(uint8_t *out, size_t cap);
void   board_uplink_pop(void);

/* --- Devices ------------------------------------------------------------------- */
/* The home's devices and when each was last heard (members.h). One table, for
 * the check in board_message_send() and for the bridge's report of its
 * neighbours. It starts with the devices kept from before the restart; the
 * server's session adds each one it hears or that joins. */
struct members;
struct members *board_devices_heard(void);
/* The device list: slots 0 to 63, kept over a restart. */
struct board_device {
    uint8_t iid[8];    /* the interface identifier, its address in the network */
    uint8_t serial[8]; /* packed (model/device.h); all 0 if not known */
    bool    removed;   /* it has left the home */
    bool    gen;       /* flips each time the slot goes to another device */
};
/* False if the slot is empty or cannot be read. */
bool board_device_get(unsigned slot, struct board_device *out);

/* --- New devices -------------------------------------------------------------- */
#define BOARD_KEY_LEN 16u
struct board_joiner {
    uint8_t ipv6[16];
    uint8_t key[BOARD_KEY_LEN]; /* the network key it was given: wipe it after use */
    bool    has_key;
};
/* The device that paired longest ago and is not popped yet; out may be NULL. A
 * device is here before any message of its own can be peeked. */
bool board_joiner_peek(struct board_joiner *out);
void board_joiner_pop(void);
/* The device is among them. but_oldest: not counting the oldest one. */
bool board_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest);

/* --- Pairing window ----------------------------------------------------------- */
/* Opens the window for secs, or for as long as the bridge allows, or closes
 * it. One request at a time: false if one is in work. A request that the radio has
 * taken always ends with a result. */
bool board_pairing_request(bool open, uint32_t secs);
/* True if the radio had not taken it: it then never happens. */
bool board_pairing_withdraw(void);
/* Once per request. secs: how long the window stays open. */
bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs);
bool board_pairing_is_open(void);

/* --- Identity and network key -------------------------------------------------- */
enum board_identity_state {
    BOARD_IDENTITY_PENDING, /* not read yet: ask again */
    BOARD_IDENTITY_NONE,    /* there is none: nothing connects */
    BOARD_IDENTITY_READY,
};
struct store_id; /* store.h: serial, EUI-64, the stock login if it has one */
/* *out stays the firmware's, so the login is never copied: NULL unless READY.
 * With NONE the bridge also shows it, so it is asked on every pass. */
enum board_identity_state board_identity_get(const struct store_id **out);
/* False if no network is in use. Never logged, and the caller wipes it. */
bool board_network_key_get(uint8_t out[BOARD_KEY_LEN]);

/* --- Updates: not for tado's cloud, but for the last one ------------------------- */
/* One block at a time, copied. session_ok: the bridge is signed in. */
bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool session_ok);
bool board_update_is_busy(void);
bool board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap);
/* The session has ended: what was received is dropped. */
void   board_update_cancel(void);
size_t board_update_status_get(char *out, size_t cap);
/* The images on the bridge and why it last started, as the session reports it. */
struct report_fw;
void board_firmware_get(struct report_fw *out);

/* --- The board itself ------------------------------------------------------------ */
/* At the radio's next quiet moment, so that no flash write is cut short. */
void board_restart(void);
/* The light that shows the server's connection. */
void board_light_set(bool on);
/* A line for the log, without its line end. Either task. It never holds a
 * serial, a key or the home's number. */
void board_log_write(const char *line);
/* What the status page says of the image (status_page.h). */
struct status_page_image;
void board_image_get(struct status_page_image *out);

/* === For the framework's model of the home alone ================================= */

/* --- Storage: raw flash, in erase units of BOARD_FLASH_UNIT bytes --------------- */
#define BOARD_FLASH_UNIT 4096u
#define BOARD_FLASH_XFER 64u
enum board_area {
    BOARD_AREA_RECORD,    /* BOARD_RECORD_UNITS: the key-value store */
    BOARD_AREA_SCHEDULES, /* BOARD_SCHEDULES_UNITS, with no server alone */
};
#define BOARD_RECORD_UNITS    2u
#define BOARD_SCHEDULES_UNITS 34u /* two for each of 16 zones and the hot water */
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

#endif
