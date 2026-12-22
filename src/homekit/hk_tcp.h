#ifndef HK_TCP_H
#define HK_TCP_H

/* The ADK's TCP stream manager on lwIP's raw API (src/homekit/hk_tcp.c). */

#include "HAPPlatform.h"
#include "hk_config.h"

#include <stdbool.h>
#include <stdint.h>

/* One stream per HomeKit connection. */
#define HK_TCP_STREAMS HK_IP_SESSIONS

/* The one manager, listening on port once the ADK opens its listener. */
HAPPlatformTCPStreamManagerRef hk_tcp_manager(uint16_t port);

/* Net task, after lwIP's input: hands accepts and stream events to the ADK.
 * True if another pass may find more to do at once. */
bool hk_tcp_poll(void);

/* The struct the ADK sees only as a pointer. */
struct HAPPlatformTCPStreamManager;

#endif
