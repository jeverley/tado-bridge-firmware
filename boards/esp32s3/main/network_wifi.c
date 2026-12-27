/* The home network over Wi-Fi (network.h). Its name and password are build
 * settings for now (Kconfig.projbuild), so an image with them is the owner's
 * alone. */
#include "network.h"

#include "bootloader_random.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include <stdatomic.h>
#include <string.h>

#define RETRY_MIN_MS 1000u
#define RETRY_MAX_MS 60000u

_Static_assert(sizeof CONFIG_BRIDGE_WIFI_NAME - 1u <= 32u, "a Wi-Fi name has 32 bytes at most");
_Static_assert(sizeof CONFIG_BRIDGE_WIFI_PASSWORD - 1u <= 63u, "a password has 63 at most");

static atomic_bool lost; /* there is no connection, and none is being made */
static atomic_bool connected;

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg, (void)base;
    if (id == WIFI_EVENT_STA_START) {
        atomic_store(&lost, true);
    } else if (id == WIFI_EVENT_STA_CONNECTED) {
        atomic_store(&connected, true);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *e = data;
        ESP_LOGW("network", "no Wi-Fi connection (reason %u)", (unsigned)e->reason);
        atomic_store(&connected, false);
        atomic_store(&lost, true);
    }
}

/* It holds the radio's calibration alone, which is made again if it is gone. */
static esp_err_t nvs_start(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        e = nvs_flash_erase();
        e = e != ESP_OK ? e : nvs_flash_init();
    }
    return e;
}

esp_err_t network_link_start(void) {
    if (sizeof CONFIG_BRIDGE_WIFI_NAME == 1u) {
        ESP_LOGW("network", "no Wi-Fi name set (idf.py menuconfig, Bridge)");
        return ESP_ERR_INVALID_STATE;
    }
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t            c    = {0};
    memcpy(c.sta.ssid, CONFIG_BRIDGE_WIFI_NAME, sizeof CONFIG_BRIDGE_WIFI_NAME - 1u);
    memcpy(c.sta.password, CONFIG_BRIDGE_WIFI_PASSWORD, sizeof CONFIG_BRIDGE_WIFI_PASSWORD - 1u);
    /* With a password, never an open or older network of the same name. */
    c.sta.threshold.authmode =
        sizeof CONFIG_BRIDGE_WIFI_PASSWORD > 1u ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    esp_err_t e = nvs_start();
    if (e == ESP_OK) {
        esp_netif_t *netif = esp_netif_create_default_wifi_sta();
        e = netif != NULL ? esp_netif_set_hostname(netif, "bridge") : ESP_ERR_NO_MEM;
    }
    e = e != ESP_OK ? e : esp_wifi_init(&init);
    e = e != ESP_OK ? e : esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    /* Without this it writes the password to the flash. */
    e = e != ESP_OK ? e : esp_wifi_set_storage(WIFI_STORAGE_RAM);
    e = e != ESP_OK ? e : esp_wifi_set_mode(WIFI_MODE_STA);
    e = e != ESP_OK ? e : esp_wifi_set_config(WIFI_IF_STA, &c);
    if (e != ESP_OK) {
        return e;
    }
    /* The two cannot use the radio together. Wi-Fi is a noise source itself. */
    bootloader_random_disable();
    e = esp_wifi_start();
    if (e != ESP_OK) {
        bootloader_random_enable();
    }
    return e;
}

void network_link_poll(uint32_t now_ms) {
    static uint32_t wait_ms, since_ms;
    static bool     waiting;
    if (atomic_load(&connected)) {
        wait_ms = 0;
    }
    if (!waiting) {
        if (!atomic_exchange(&lost, false)) {
            return;
        }
        waiting  = true;
        since_ms = now_ms;
    }
    if (now_ms - since_ms < wait_ms) {
        return;
    }
    waiting = false;
    wait_ms = wait_ms == 0                   ? RETRY_MIN_MS
              : wait_ms >= RETRY_MAX_MS / 2u ? RETRY_MAX_MS
                                             : 2u * wait_ms;
    if (esp_wifi_connect() != ESP_OK) {
        atomic_store(&lost, true);
    }
}
