/* The settings storage (settings.h). */
#include "settings.h"

#include "bridge.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include <string.h>

#define TAG      "settings"
#define SAVE_MS  10000u
#define SPACE    "network"
#define WIFI     "wifi"
#define PASSWORD "setup"

#if CONFIG_BRIDGE_NETWORK_WIFI
_Static_assert(sizeof CONFIG_BRIDGE_WIFI_NAME <= WIFI_NAME_MAX,
               "a Wi-Fi name has 32 bytes at most");
_Static_assert(sizeof CONFIG_BRIDGE_WIFI_PASSWORD <= WIFI_PASSWORD_MAX,
               "a password has 63 at most");
#endif

void settings_start(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* It cannot be read any more, so nothing is lost that is not lost already. */
        ESP_LOGW(TAG, "the storage starts again, empty: %s", esp_err_to_name(e));
        e = nvs_flash_erase();
        e = e != ESP_OK ? e : nvs_flash_init();
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "no storage: %s", esp_err_to_name(e));
    }
}

static bool blob_read(const char *name, void *out, size_t n) {
    nvs_handle_t h;
    size_t       is = n;
    bool         ok = false;
    if (nvs_open(SPACE, NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_blob(h, name, out, &is) == ESP_OK && is == n;
        nvs_close(h);
    }
    return ok;
}

static bool blob_write(const char *name, const void *p, size_t n) {
    nvs_handle_t h;
    bool         ok = false;
    if (nvs_open(SPACE, NVS_READWRITE, &h) == ESP_OK) {
        ok = nvs_set_blob(h, name, p, n) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    return ok;
}

bool settings_wifi_get(struct wifi_details *out) {
    if (blob_read(WIFI, out, sizeof *out) && memchr(out->name, '\0', sizeof out->name) != NULL
        && memchr(out->password, '\0', sizeof out->password) != NULL) {
        return true;
    }
    memset(out, 0, sizeof *out);
#if CONFIG_BRIDGE_NETWORK_WIFI
    memcpy(out->name, CONFIG_BRIDGE_WIFI_NAME, sizeof CONFIG_BRIDGE_WIFI_NAME);
    memcpy(out->password, CONFIG_BRIDGE_WIFI_PASSWORD, sizeof CONFIG_BRIDGE_WIFI_PASSWORD);
#endif
    return out->name[0] != '\0';
}

bool settings_wifi_set(const struct wifi_details *d) {
    return blob_write(WIFI, d, sizeof *d);
}

bool settings_setup_password_get(char out[SETUP_PASSWORD_MAX]) {
    static const char SIGNS[] = "abcdefghjkmnpqrstuvwxyz23456789-"; /* none that look alike */
    _Static_assert(sizeof SIGNS == 33u, "32 signs, all as likely");
    if (blob_read(PASSWORD, out, SETUP_PASSWORD_MAX)
        && memchr(out, '\0', SETUP_PASSWORD_MAX) == out + SETUP_PASSWORD_MAX - 1u) {
        return true;
    }
    uint8_t r[SETUP_PASSWORD_MAX - 1u];
    esp_fill_random(r, sizeof r);
    for (unsigned i = 0; i < sizeof r; i++) {
        out[i] = SIGNS[r[i] % 32u];
    }
    out[sizeof r] = '\0';
    return blob_write(PASSWORD, out, SETUP_PASSWORD_MAX);
}

/* Any other value is what the memory had when the power came on. */
#define ASKED 0x5E7A5CEDu
static RTC_NOINIT_ATTR uint32_t asked;

void settings_restart(uint32_t now_ms, uint32_t since_ms) {
    if (bridge_is_saved() || now_ms - since_ms >= SAVE_MS) {
        esp_restart();
    }
}

void settings_setup_ask(void) {
    asked = ASKED;
}
bool settings_setup_is_asked(void) {
    const bool is = asked == ASKED;
    asked         = 0;
    return is;
}
