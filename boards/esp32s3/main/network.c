/* The home network (network.h): the parts that do not depend on how it
 * connects. */
#include "network.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"

static bool started;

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
    if (e == ESP_OK) {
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
    if (started) {
        network_link_poll(now_ms);
        time_client_poll(now_ms);
        status_socket_poll(now_ms);
    }
}
