#ifndef NETWORK_H
#define NETWORK_H

/* The home network. The bridge runs its devices without one, so nothing here
 * waits for it, and a failure leaves only the log.
 *
 * How it connects is chosen by which file is built (CMakeLists.txt):
 * network_wifi.c, or network_emulator.c. */

#include "esp_err.h"

#include <stdint.h>

/* From the bridge's task, once and then every pass. */
void network_start(void);
void network_poll(uint32_t now_ms);

/* What network_wifi.c or network_emulator.c provides, after the stack and
 * the event loop are there. */
esp_err_t network_link_start(void);
void      network_link_poll(uint32_t now_ms);

/* time_client.c: asks a time server and gives the framework its answer. */
void time_client_start(void);
void time_client_poll(uint32_t now_ms);
void time_client_ask(void); /* now, as there is a network. From any task */

/* status_socket.c: the status page and the set-up page on port 80. */
void status_socket_poll(uint32_t now_ms);

/* setup_button.c: the set-up page's button and light. */
void setup_button_start(void);
void setup_button_poll(uint32_t now_ms);

#endif
