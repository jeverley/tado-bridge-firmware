#ifndef LOCAL_PROTOCOL_H
#define LOCAL_PROTOCOL_H

/* What a local protocol, such as HomeKit, provides to the bridge: src/net.c
 * and src/radio_flash.c call these. An image with no protocol has
 * src/local/no_protocol.c. What a protocol uses is framework/include/local.h. */

#include <stdbool.h>
#include <stdint.h>

struct netif;

/* After rng_init(), before the interface is up: waits for the key-value
 * store (the radio task loads it, framework_flash_boot()). A protocol then
 * makes what it needs on the first start. */
void local_protocol_boot(void);

/* Every pass of the net task's loop, after lwIP's input and timers. has_addr:
 * DHCP gave an address; the local protocol starts serving at the first one.
 * True if another pass may find more to do at once. */
bool local_protocol_poll(struct netif *netif, bool has_addr);

/* Milliseconds until the local protocol's next timer, for the net task's wait;
 * UINT32_MAX if none. */
uint32_t local_protocol_next_ms(void);

/* The interface's address changed: mDNS announces again. */
void local_protocol_address_changed(void);

/* Radio task, a reset: asks the net task to clear the local protocol's
 * keys and pairings and to stop it. What the owner pairs with, such as a
 * code on a label, stays. With everything, as for a factory reset, what the local
 * framework keeps goes too (storage/snapshot.h): the zones, what was learned
 * about the devices, and the time zone. Once local_kvs_reset_is_applied(),
 * framework_reset() finishes it. */
void local_protocol_reset_request(bool everything);

#endif
