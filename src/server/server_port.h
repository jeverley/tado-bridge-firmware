#ifndef SERVER_PORT_H
#define SERVER_PORT_H

/* What a server's connection (src/server/) needs from the bridge it runs on
 * (docs/server-port.md): the devices, pairing, updates and the board. On this
 * bridge src/board/server_port.c provides it. Together with the framework's
 * bridge_port.h it is what another board has to bring. */

#include "fwupd.h"       /* enum fwupd_rc */
#include "pair_remote.h" /* enum pair_remote_rc */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All of these are called from the session's task alone, and none waits. What
 * takes time is asked for with one function and collected with another. */

/* --- Identity ---------------------------------------------------------------- */
enum server_port_identity_state {
    SERVER_PORT_IDENTITY_PENDING, /* not read yet: ask again */
    SERVER_PORT_IDENTITY_NONE,    /* there is none: nothing connects */
    SERVER_PORT_IDENTITY_READY,
};
struct store_id; /* store.h: serial, EUI-64, the stock login if it has one */
/* *out stays the firmware's, so the login is never copied: NULL unless READY.
 * With NONE the bridge also shows it, so it is asked on every pass. */
enum server_port_identity_state server_port_identity_get(const struct store_id **out);

/* --- Devices' messages -------------------------------------------------------- */
/* To a device, through the radio. False if nothing is sent: it is not one of
 * the home's (server_port_devices()), or the queue is full. */
bool server_port_message_send(const uint8_t  ipv6[16],
                              uint16_t       udp_port,
                              const uint8_t *coap,
                              size_t         len);
/* The oldest message from a device, in the server's frame (relay.h), and its
 * length: 0 if there is none. It stays the oldest until it is popped. */
size_t server_port_uplink_peek(uint8_t *out, size_t cap);
void   server_port_uplink_pop(void);
/* The home's devices and when each was last heard (members.h). One table, for
 * the check above and for the bridge's report of its neighbours. It starts
 * with the devices kept from before the restart; the session adds each one it
 * hears or that joins. */
struct members;
struct members *server_port_devices(void);

/* --- New devices -------------------------------------------------------------- */
#define SERVER_PORT_KEY_LEN 16u
struct server_port_joiner {
    uint8_t ipv6[16];
    uint8_t key[SERVER_PORT_KEY_LEN]; /* the network key it was given: wipe it after use */
    bool    has_key;
};
/* The device that paired longest ago and is not popped yet; out may be NULL. A
 * device is here before any message of its own can be peeked. */
bool server_port_joiner_peek(struct server_port_joiner *out);
void server_port_joiner_pop(void);
/* The device is among them. but_oldest: not counting the oldest one. */
bool server_port_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest);

/* --- Pairing window ----------------------------------------------------------- */
/* Opens the window for secs, or for as long as the bridge allows, or closes
 * it. One request at a time: false if one is in work. A request that the radio has
 * taken always ends with a result. */
bool server_port_pairing_request(bool open, uint32_t secs);
/* True if the radio had not taken it: it then never happens. */
bool server_port_pairing_withdraw(void);
/* Once per request. secs: how long the window stays open. */
bool server_port_pairing_result_take(enum pair_remote_rc *rc, uint32_t *secs);
bool server_port_pairing_is_open(void);

/* --- Network key -------------------------------------------------------------- */
/* False if no network is in use. Never logged, and the caller wipes it. */
bool server_port_network_key_get(uint8_t out[SERVER_PORT_KEY_LEN]);

/* --- Updates: not for tado's cloud, but for the last one ------------------------- */
/* One block at a time, copied. session_ok: the bridge is signed in. */
bool server_port_update_block(
    uint32_t num, bool more, const uint8_t *data, size_t len, bool session_ok);
bool server_port_update_is_busy(void);
bool server_port_update_result_take(enum fwupd_rc *rc, char *why, size_t cap);
/* The session has ended: what was received is dropped. */
void   server_port_update_cancel(void);
size_t server_port_update_status_get(char *out, size_t cap);
/* The images on the bridge and why it last started, as the session reports it. */
struct report_fw;
void server_port_firmware_get(struct report_fw *out);

/* --- Bridge ------------------------------------------------------------------- */
/* At the radio's next quiet moment, so that no flash write is cut short. */
void server_port_restart(void);
void server_port_light_set(bool on);

#endif
