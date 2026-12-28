/* The home network (network.h): the parts that do not depend on how it
 * connects. */
#include "network.h"
#include "settings.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"

#define SETUP_MS   600000u /* then back to the home network, if there is one */
#define RESTART_MS 2000u   /* for the page to be sent */

static bool     started, setup, setup_ends, setup_over;
static uint32_t saved_ms, over_ms;

static void on_address(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg, (void)base;
    if (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_ETH_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        ESP_LOGI("network", "address " IPSTR, IP2STR(&e->ip_info.ip));
        time_client_ask();
    }
}

void network_start(void) {
    esp_err_t e = esp_netif_init();
    e           = e != ESP_OK ? e : esp_event_loop_create_default();
    e = e != ESP_OK ? e : esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_address, NULL);
    const bool needed = network_setup_is_needed();
    setup             = settings_setup_is_asked() || needed;
    setup_ends        = !needed;
    if (e == ESP_OK && setup) {
        e = network_setup_link_start();
        e = e != ESP_OK ? e : setup_page_start();
    } else if (e == ESP_OK) {
        time_client_start(); /* before the first address */
        e = network_link_start();
    }
    if (e != ESP_OK) {
        ESP_LOGE("network", "no network: %s", esp_err_to_name(e));
        return;
    }
    started = true;
}

void network_poll(uint32_t now_ms) {
    if (started && setup) {
        if (!setup_page_is_saved()) {
            saved_ms = now_ms;
        }
        if (!setup_over
            && (now_ms - saved_ms >= RESTART_MS || (setup_ends && now_ms >= SETUP_MS))) {
            ESP_LOGW("network", "setup: ends with a restart");
            setup_over = true;
            over_ms    = now_ms;
        }
        if (setup_over) {
            settings_restart(now_ms, over_ms);
        }
    } else if (started) {
        network_link_poll(now_ms);
        time_client_poll(now_ms);
        web_socket_poll(now_ms);
    }
}
