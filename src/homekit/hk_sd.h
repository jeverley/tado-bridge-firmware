#ifndef HK_SD_H
#define HK_SD_H

/* The ADK's service discovery on lwIP's mDNS responder (src/homekit/hk_sd.c). */

#include "HAPPlatform.h"

struct netif;

/* Net task, once the interface is up: starts the responder for the bridge's
 * hostname (<hostname>.local) and returns the ADK's handle. */
HAPPlatformServiceDiscoveryRef hk_sd_init(struct netif *netif, const char *hostname);

/* Net task: the interface's address changed. */
void hk_sd_netif_changed(void);

struct HAPPlatformServiceDiscovery;

#endif
