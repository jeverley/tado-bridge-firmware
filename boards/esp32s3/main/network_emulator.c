/* The emulator's Ethernet in place of Wi-Fi, which it does not have
 * (network.h). No real chip has this device. */
#include "network.h"
#include "settings.h"

#include "esp_eth.h"
#include "esp_netif.h"
#include "sdkconfig.h"

#include <string.h>

/* The form is on the Ethernet then, and what it takes is only kept. */
bool network_setup_is_needed(void) {
#if CONFIG_BRIDGE_SETUP_FIRST
    struct wifi_details d;
    return !settings_wifi_get(&d);
#else
    return false;
#endif
}
esp_err_t network_setup_link_start(void) {
    return network_link_start();
}
bool network_setup_found_get(unsigned i, char out[33]) {
    static const char *const NAMES[] = {"A home", "\"><script>"};
    if (i < 2u) {
        strcpy(out, NAMES[i]);
    }
    return i < 2u;
}

esp_err_t network_link_start(void) {
    const esp_netif_config_t nc    = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t             *netif = esp_netif_new(&nc);
    const eth_mac_config_t   mc    = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t         pc    = ETH_PHY_DEFAULT_CONFIG();
    pc.autonego_timeout_ms         = 100;
    esp_eth_config_t c =
        ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mc), esp_eth_phy_new_dp83848(&pc));
    esp_eth_handle_t h = NULL;
    esp_err_t        e = netif != NULL ? esp_eth_driver_install(&c, &h) : ESP_ERR_NO_MEM;
    e                  = e != ESP_OK ? e : esp_netif_attach(netif, esp_eth_new_netif_glue(h));
    return e != ESP_OK ? e : esp_eth_start(h);
}

void network_link_poll(uint32_t now_ms) {
    (void)now_ms;
}
