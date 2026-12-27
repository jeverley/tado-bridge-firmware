#ifndef MATTER_LWIP_H
#define MATTER_LWIP_H

/* The Matter stack's network, over lwIP: its two UDP ports and the interface's
 * IPv6 addresses. The host tests run this same file. */

#include <stdbool.h>
#include <stdint.h>

struct netif;

/* Once the interface is up. False if lwIP has no room. */
bool matter_lwip_init(struct netif *netif);

/* Tells the stack when the interface's IPv6 addresses have changed. */
void matter_lwip_poll(void);

#endif
