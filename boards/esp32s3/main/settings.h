#ifndef SETTINGS_H
#define SETTINGS_H

/* The settings storage (ESP-IDF's NVS, the partition "nvs"): the Wi-Fi details, the listener's
 * settings (listener/listener.c) and the calibration of the Wi-Fi radio. It is not encrypted. What
 * the framework keeps is not in it. */

#include "wifi_form.h"

#include <stdbool.h>
#include <stdint.h>

void settings_start(void);

/* The home network, from the phone or else from the build. False if there is none. */
bool settings_wifi_get(struct wifi_details *out);
bool settings_wifi_set(const struct wifi_details *d);

/* The password of the board's own network for the setup: made at random once, and kept. */
#define SETUP_PASSWORD_MAX 13u /* with its NUL */
bool settings_setup_password_get(char out[SETUP_PASSWORD_MAX]);

/* Restarts once the framework has saved everything, or after 10 s at most: call it each pass from
 * since_ms on. In the bridge's task. */
void settings_restart(uint32_t now_ms, uint32_t since_ms);

/* The next start opens the setup, also with a home network. Kept over a restart alone. */
void settings_setup_ask(void);
bool settings_setup_is_asked(void); /* once */

#endif
