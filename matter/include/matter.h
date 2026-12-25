#ifndef MATTER_H
#define MATTER_H

/* A small Matter stack for the bridge (docs/matter.md). It knows no board and
 * no operating system: matter_port.h is what it needs from them.
 * Everything is called from one task, and nothing here waits. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MATTER_PORT      5540u
#define MATTER_PORT_MDNS 5353u
/* The most one UDP datagram holds: an IPv6 packet of 1280 bytes. */
#define MATTER_MTU 1232u

struct matter_addr {
    uint8_t  ip[16]; /* IPv6 */
    uint16_t port;
};

/* Once the random numbers work and before the first datagram. */
void matter_init(uint32_t now_ms);

/* A datagram for MATTER_PORT. It is copied. False if the one before is still
 * being worked on: it is then dropped, and the sender sends it again. */
bool matter_receive(const struct matter_addr *from, const void *data, size_t n);

/* A datagram for MATTER_PORT_MDNS. Only looked at during the call. */
void matter_mdns_receive(const struct matter_addr *from, const void *data, size_t n);

/* The interface has other addresses than before: tells the network again. */
void matter_address_changed(void);

/* The addresses that messages to groups of rooms go to: false once there are no more. The
 * interface has to join them. */
#define MATTER_GROUP_ADDRESSES 8u
bool matter_group_address(unsigned i, uint8_t ip[16]);

/* Does at most one long step, such as one of P-256. True if there is more to
 * do at once: the caller lets others run and calls again. */
bool matter_poll(uint32_t now_ms);

/* Milliseconds until the next timer, UINT32_MAX for none. */
uint32_t matter_next_ms(uint32_t now_ms);

/* It knows its apps from before the start. Until then nothing gets an answer and nobody can
 * pair. Usually it takes a second, but minutes after an update that replaced another protocol's
 * image (docs/local-apps.md, "Resets"). */
bool matter_is_ready(void);

/* Lets one app pair for so long, at most 15 minutes. The code is new each
 * time and is kept nowhere: eleven digits, and the text of a QR code, or NULL. False
 * while another is being worked out, an app is pairing, or it is not ready yet. */
#define MATTER_CODE_MAX 12u
#define MATTER_QR_MAX   23u
bool matter_window_open(uint32_t now_ms,
                        uint16_t seconds,
                        char     code[MATTER_CODE_MAX],
                        char     qr[MATTER_QR_MAX]);
void matter_window_close(void);
bool matter_window_is_open(void);

/* How many apps are paired. */
unsigned matter_apps_count(void);

#endif
