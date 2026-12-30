/* The home network over Wi-Fi (network.h), and the board's own network on which a phone gives it
 * the name and password. Nothing here has run on a real board. */
#include "network.h"
#include "settings.h"

#include "bootloader_random.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "mbedtls/platform_util.h"

#include <stdatomic.h>
#include <string.h>

#define TAG          "network"
#define RETRY_MIN_MS 1000u
#define RETRY_MAX_MS 60000u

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
        ESP_LOGW(TAG, "no Wi-Fi connection (reason %u)", (unsigned)e->reason);
        atomic_store(&connected, false);
        network_is_lost();
        atomic_store(&lost, true);
    }
}

/* What both kinds of network need before they are set up. */
static esp_err_t wifi_prepare(esp_event_handler_t handler) {
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t                e    = esp_wifi_init(&init);
    e = e != ESP_OK ? e : esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, handler, NULL);
    /* Its own copy of a password would stay in the flash. */
    return e != ESP_OK ? e : esp_wifi_set_storage(WIFI_STORAGE_RAM);
}

static esp_err_t wifi_start(void) {
    /* The two cannot use the radio together. Wi-Fi is a noise source itself. */
    bootloader_random_disable();
    const esp_err_t e = esp_wifi_start();
    if (e != ESP_OK) {
        bootloader_random_enable();
    }
    return e;
}

bool network_setup_is_needed(void) {
    struct wifi_details d;
    const bool          is = !settings_wifi_get(&d);
    mbedtls_platform_zeroize(&d, sizeof d);
    return is;
}

esp_err_t network_link_start(void) {
    struct wifi_details d;
    if (!settings_wifi_get(&d)) {
        return ESP_ERR_INVALID_STATE;
    }
    wifi_config_t c = {0};
    memcpy(c.sta.ssid, d.name, strlen(d.name));
    memcpy(c.sta.password, d.password, strlen(d.password));
    /* With a password, never an open or older network of the same name. */
    c.sta.threshold.authmode = d.password[0] != '\0' ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    mbedtls_platform_zeroize(&d, sizeof d);

    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_err_t    e     = netif != NULL ? esp_netif_set_hostname(netif, "bridge") : ESP_ERR_NO_MEM;
    e                  = e != ESP_OK ? e : wifi_prepare(on_wifi);
    e                  = e != ESP_OK ? e : esp_wifi_set_mode(WIFI_MODE_STA);
    e                  = e != ESP_OK ? e : esp_wifi_set_config(WIFI_IF_STA, &c);
    mbedtls_platform_zeroize(&c, sizeof c);
    return e != ESP_OK ? e : wifi_start();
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

/* --- The board's own network ------------------------------------------------------- */
#define SETUP_NAME "bridge-setup"
#define FOUND_MAX  20u

static portMUX_TYPE found_mux = portMUX_INITIALIZER_UNLOCKED;
static char         found[FOUND_MAX][WIFI_NAME_MAX];
static unsigned     found_n;

static void found_take(void) {
    static wifi_ap_record_t r[FOUND_MAX]; /* the strongest first */
    uint16_t                n = FOUND_MAX;
    if (esp_wifi_scan_get_ap_records(&n, r) != ESP_OK) {
        return;
    }
    portENTER_CRITICAL(&found_mux);
    found_n = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned k = 0;
        while (k < found_n && strcmp(found[k], (const char *)r[i].ssid) != 0) {
            k++;
        }
        if (k == found_n && r[i].ssid[0] != '\0') { /* several can have one name */
            strlcpy(found[found_n++], (const char *)r[i].ssid, WIFI_NAME_MAX);
        }
    }
    portEXIT_CRITICAL(&found_mux);
}

bool network_setup_found_get(unsigned i, char out[33]) {
    portENTER_CRITICAL(&found_mux);
    const bool is = i < found_n;
    if (is) {
        memcpy(out, found[i], WIFI_NAME_MAX);
    }
    portEXIT_CRITICAL(&found_mux);
    return is;
}

static void on_setup(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg, (void)base, (void)data;
    if (id == WIFI_EVENT_STA_START) {
        (void)esp_wifi_scan_start(NULL, false);
    } else if (id == WIFI_EVENT_SCAN_DONE) {
        found_take();
    }
}

esp_err_t network_setup_link_start(void) {
    char          password[SETUP_PASSWORD_MAX];
    wifi_config_t c = {.ap = {.ssid           = SETUP_NAME,
                              .ssid_len       = sizeof SETUP_NAME - 1u,
                              .channel        = 1,
                              .authmode       = WIFI_AUTH_WPA2_WPA3_PSK,
                              .max_connection = 2,
                              .pmf_cfg        = {.capable = true}}};
    if (!settings_setup_password_get(password)) {
        return ESP_ERR_INVALID_STATE; /* never an open one */
    }
    memcpy(c.ap.password, password, sizeof password);
    /* The station's side only looks which networks there are. */
    esp_err_t e =
        esp_netif_create_default_wifi_ap() != NULL && esp_netif_create_default_wifi_sta() != NULL
            ? ESP_OK
            : ESP_ERR_NO_MEM;
    e = e != ESP_OK ? e : wifi_prepare(on_setup);
    e = e != ESP_OK ? e : esp_wifi_set_mode(WIFI_MODE_APSTA);
    e = e != ESP_OK ? e : esp_wifi_set_config(WIFI_IF_AP, &c);
    e = e != ESP_OK ? e : wifi_start();
    if (e == ESP_OK) {
        ESP_LOGW(TAG,
                 "setup: join the Wi-Fi \"" SETUP_NAME "\" with the password %s and open "
                 "http://192.168.4.1/",
                 password);
    }
    return e;
}
