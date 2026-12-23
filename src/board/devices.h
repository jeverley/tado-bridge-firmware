#ifndef DEVICES_H
#define DEVICES_H

/* The devices of the home, for the net task: with a server and with none. The
 * radio task has its own (src/link.c). */

#include "members.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The table, with the devices of the device list (src/devlist.h) in it once
 * the radio task has read that. Those listed later come in by what is heard
 * from them. */
struct members *devices(uint32_t now_ms);

/* CoAP to one of them, through the radio task's queue: false, and nothing is
 * sent, if it is none of them or the queue is full. */
bool devices_message_send(const uint8_t  ipv6[16],
                          uint16_t       udp_port,
                          const uint8_t *coap,
                          size_t         len);

#endif
