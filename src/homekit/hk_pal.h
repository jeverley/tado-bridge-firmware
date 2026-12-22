#ifndef HK_PAL_H
#define HK_PAL_H

/* The ADK's platform on the bridge, apart from the run loop, TCP and mDNS
 * (src/homekit/hk_pal.c). Net task. */

#include "HAPPlatform.h"

/* The key-value store's handle for HAPPlatform. */
HAPPlatformKeyValueStoreRef hk_pal_kvs(void);

/* Once the store is ready: loads the setup information, or makes it on the
 * first start. Returns the setup manager's handle for HAPPlatform. */
HAPPlatformAccessorySetupRef hk_pal_setup_boot(void);

/* The setup code and setup ID in use, for the log while unpaired. */
const HAPSetupCode *hk_pal_setup_code(void);
const HAPSetupID   *hk_pal_setup_id(void);

struct HAPPlatformKeyValueStore;
struct HAPPlatformAccessorySetup;

#endif
