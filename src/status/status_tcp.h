#ifndef STATUS_TCP_H
#define STATUS_TCP_H

/* The status page's text (framework/include/status_page.h) over lwIP. Net task only;
 * host test tests/host/test_status_tcp.c. */

#include <stdint.h>

#define STATUS_PAGE_TCP_PORT 80u

/* Every pass of the net task's loop. */
void status_page_poll(uint32_t now_ms);

#endif
