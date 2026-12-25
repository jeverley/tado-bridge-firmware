#ifndef BRIDGE_PROTOCOL_STORAGE_H
#define BRIDGE_PROTOCOL_STORAGE_H

/* For an image without the framework's model. It keeps nothing for a local protocol, but an earlier
 * image may have. An image with the model has bridge_reset() (bridge_network.h).
 * bridge/storage/flash_wipe.c */

#include <stdbool.h>

/* A factory reset: erases all that a local protocol kept, the keys of its apps among it. The
 * flash's task, at a quiet moment: about 2 s if all of it was used and 8 s at worst. False if a
 * part would not go. */
bool bridge_protocol_storage_erase(void);

#endif
