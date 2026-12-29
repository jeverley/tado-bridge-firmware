#ifndef NETWORK_H
#define NETWORK_H

/* The home network. The bridge runs its devices without one, so nothing here
 * waits for it, and a failure leaves only the log.
 *
 * How it connects is chosen by which file is built (CMakeLists.txt):
 * network_wifi.c, or network_emulator.c. */

#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

/* From the bridge's task, once and then every pass. */
void network_start(void);
void network_poll(uint32_t now_ms);

/* For the screen: the board's address in the home network, empty while it has none, and whether the
 * setup below is on. */
#define NETWORK_ADDRESS_MAX 16u
void network_address_get(char out[NETWORK_ADDRESS_MAX]);
bool network_setup_is_on(void);
void network_is_lost(void); /* from network_wifi.c, in any task */

/* What network_wifi.c or network_emulator.c provides, after the stack and
 * the event loop are there. */
esp_err_t network_link_start(void);
void      network_link_poll(uint32_t now_ms);

/* The setup, in place of the home network until the next start: a link that a phone can reach, and
 * setup_page.c on it, which takes the Wi-Fi details. */
bool      network_setup_is_needed(void); /* there are none */
esp_err_t network_setup_link_start(void);
bool      network_setup_found_get(unsigned i, char out[33]); /* the networks around, by name */
esp_err_t setup_page_start(void);
bool      setup_page_is_saved(void);

/* time_client.c: asks a time server and gives the framework its answer. */
void time_client_start(void);
void time_client_poll(uint32_t now_ms);
void time_client_ask(void); /* now, as there is a network. From any task */

/* web_socket.c: the config page on port 80. */
void web_socket_poll(uint32_t now_ms);

/* config_button.c: the config page's button and light. Held for 5 s, the button opens the setup. */
void config_button_start(void);
void config_button_poll(uint32_t now_ms);

#endif
