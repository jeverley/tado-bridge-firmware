/* The listener's side of the bridge's task (listener.h): its settings, its log, and what the config
 * page asks for. The network's key is kept in the settings storage and not in the radio's records,
 * so that this board can never take the listened-to network for its own. */
#include "listener.h"

#include "bridge_listener.h"
#include "bridge_network.h"
#include "log_ring.h"

#include "mbedtls/platform_util.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "sdkconfig.h"

#include <stdio.h>
#include <time.h>

#define TAG        "listener"
#define LOG_BYTES  (4u * 1024u * 1024u)
#define LOG_LEAST  (512u * 1024u)
#define LOG_SMALL  (32u * 1024u)  /* without PSRAM */
#define SPARE      (256u * 1024u) /* of the PSRAM, for all else */
#define LINES      200u           /* on the page */
#define FRAMES     32u            /* in one pass */
#define RESTART_MS 1500u          /* for the answer to the page */

static bool                on;
static struct log_ring     ring;
static struct listen_frame frame;
static int64_t             heard_us; /* the last whole frame, 0 for none */

static bool     restarts;
static uint32_t restart_from_ms, clock_ms;

/* --- Settings ------------------------------------------------------------------- */
#define SPACE  "listener"
#define ON     "on"
#define SECRET "network"

static bool on_read(void) {
    nvs_handle_t h;
#if CONFIG_BRIDGE_LISTEN_FIRST
    uint8_t v = 1;
#else
    uint8_t v = 0;
#endif
    if (nvs_open(SPACE, NVS_READONLY, &h) == ESP_OK) {
        (void)nvs_get_u8(h, ON, &v); /* as it was if there is none */
        nvs_close(h);
    }
    return v == 1u;
}

static esp_err_t on_write(bool v) {
    nvs_handle_t h;
    esp_err_t    e = nvs_open(SPACE, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_u8(h, ON, v);
        e = e != ESP_OK ? e : nvs_commit(h);
        nvs_close(h);
    }
    return e;
}

static bool secret_read(struct listen_secret *s) {
    nvs_handle_t h;
    size_t       n  = sizeof *s;
    bool         ok = false;
    if (nvs_open(SPACE, NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_blob(h, SECRET, s, &n) == ESP_OK && n == sizeof *s;
        nvs_close(h);
    }
    return ok;
}

/* NULL: none any more. */
static esp_err_t secret_write(const struct listen_secret *s) {
    nvs_handle_t h;
    esp_err_t    e = nvs_open(SPACE, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = s != NULL ? nvs_set_blob(h, SECRET, s, sizeof *s) : nvs_erase_key(h, SECRET);
        e = s == NULL && e == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : e;
        e = e != ESP_OK ? e : nvs_commit(h);
        nvs_close(h);
    }
    return e;
}

/* --- For the page ----------------------------------------------------------------- */
static bool is_on(void) {
    return on;
}

static enum bridge_rc is_on_set(bool v) {
    if (on_write(v) != ESP_OK) {
        return BRIDGE_NOT_KEPT;
    }
    restarts        = v != on;
    restart_from_ms = clock_ms;
    return BRIDGE_OK;
}

static enum bridge_rc key_forget(void) {
    if (secret_write(NULL) != ESP_OK) {
        return BRIDGE_NOT_KEPT;
    }
    if (on) {
        listen_init(NULL);
    }
    return BRIDGE_OK;
}

static void status_get(struct bridge_listener_status *out) {
    const struct listen_counts *n = listen_counts();
    const enum listen_key_state k = listen_key_state();
    *out                          = (struct bridge_listener_status){
        .key          = k == LISTEN_KEY_IN_USE  ? BRIDGE_LISTENER_KEY_IN_USE
                        : k == LISTEN_KEY_FOUND ? BRIDGE_LISTENER_KEY_FOUND
                        : n->wrapped != 0       ? BRIDGE_LISTENER_KEY_WRAPPED
                                                : BRIDGE_LISTENER_KEY_NONE,
        .is_receiving = listen_radio_is_receiving(),
        .messages     = n->messages,
        .repeats      = n->repeats,
        .damaged      = n->damaged,
        .foreign      = n->no_key + n->wrong_key,
        .incomplete   = n->incomplete,
        .lost         = listen_radio_lost_get(),
        .has_heard    = heard_us != 0,
        .heard_s      = (uint32_t)((esp_timer_get_time() - heard_us) / 1000000),
    };
}

static void log_range_get(bool all, uint64_t *from, uint64_t *to) {
    /* Of a full log not the very oldest, which would go before it is sent. */
    const uint64_t safe = ring.end - (ring.cap - ring.cap / 32u);
    *from = !all                                                ? log_ring_last(&ring, LINES)
            : ring.end - ring.begin > ring.cap - ring.cap / 32u ? log_ring_line(&ring, safe)
                                                                : ring.begin;
    *to   = ring.end;
}

static size_t log_read(uint64_t *at, char *out, size_t cap) {
    return log_ring_read(&ring, at, out, cap);
}

/* --- The log ------------------------------------------------------------------------ */
void listen_line(const char *line, size_t len) {
    log_ring_add(&ring, line, len);
#if CONFIG_BRIDGE_DEVICES_PRETEND_CHIP
    ESP_LOGI(TAG, "%s", line); /* never of a real network */
#endif
}

/* The framework's clock has whole seconds: when the last one began. */
static uint32_t second, second_ms;
static bool     time_known;

static void time_poll(uint32_t now_ms) {
    uint32_t s;
    if (bridge_clock_get(now_ms, &s) && (!time_known || s != second)) {
        time_known = true;
        second     = s;
        second_ms  = now_ms;
    }
}

static void when_text(char out[40], uint32_t at_ms) {
    if (!time_known) {
        snprintf(
            out, 40, "+%lu.%02u", (unsigned long)(at_ms / 1000u), (unsigned)(at_ms % 1000u / 10u));
        return;
    }
    const int64_t ms = (int64_t)second * 1000 + (int32_t)(at_ms - second_ms);
    const time_t  t  = (time_t)(ms / 1000);
    struct tm     d;
    gmtime_r(&t, &d);
    const size_t n = strftime(out, 40, "%Y-%m-%d %H:%M:%S", &d);
    snprintf(out + n, 40 - n, ".%02u", (unsigned)(ms % 1000 / 10));
}

/* --- The bridge's task ---------------------------------------------------------------- */
bool listener_start(void) {
    static const struct bridge_listener L = {
        is_on, is_on_set, key_forget, status_get, log_range_get, log_read};
    struct listen_secret s;
    bridge_listener_set(&L);
    on = on_read();
    if (!on) {
        return false;
    }
    size_t n = LOG_BYTES; /* a board with 2 MB of PSRAM has room for less */
    char  *b = NULL;
    for (; b == NULL && n >= LOG_LEAST; n /= 2u) {
        if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >= n + SPARE) {
            b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
        }
        if (b != NULL) {
            break;
        }
    }
    if (b == NULL) {
        n = LOG_SMALL;
        b = malloc(n);
    }
    configASSERT(b != NULL);
    log_ring_init(&ring, b, n);
    /* Places after a restart are others, so that a page that goes on reading sees it. They stay
     * below 2^53, the most that a browser counts exactly. */
    ring.begin = ring.end = (uint64_t)(esp_random() | 1u) << 20;
    const bool has_key    = secret_read(&s);
    listen_init(has_key ? &s : NULL);
    mbedtls_platform_zeroize(&s, sizeof s);
    ESP_LOGI(
        TAG, "on, with %u KB for its log and %s key", (unsigned)(n / 1024u), has_key ? "a" : "no");
    listen_radio_start();
    ESP_LOGI(TAG,
             "%u KB of internal memory left",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024u));
    return true;
}

void listener_poll(uint32_t now_ms) {
    struct listen_secret s;
    clock_ms = now_ms;
    if (restarts && now_ms - restart_from_ms >= RESTART_MS) {
        ESP_LOGW(TAG, "restarts, as it was turned %s", on ? "off" : "on");
        esp_restart();
    }
    if (!on) {
        return;
    }
    time_poll(now_ms);
    for (unsigned i = 0; i < FRAMES && listen_radio_take(&frame); i++) {
        char when[40];
        when_text(when, frame.at_ms);
        heard_us = frame.crc_ok ? esp_timer_get_time() : heard_us;
        listen_frame(frame.b, frame.len, frame.crc_ok, when, frame.at_ms);
    }
    if (listen_secret_take(&s)) {
        ESP_LOGI(TAG, "key found, %s", secret_write(&s) == ESP_OK ? "saved" : "NOT saved");
        mbedtls_platform_zeroize(&s, sizeof s);
    }
}
