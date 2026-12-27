#ifndef WEB_TCP_H
#define WEB_TCP_H

/* The status page or, with no server, the config page (bridge/include) over lwIP. Net task only;
 * host test tests/host/test_web_tcp.c. */

#include <stdint.h>

#define WEB_TCP_PORT 80u

/* Every pass of the net task's loop. */
void web_poll(uint32_t now_ms);

#endif
