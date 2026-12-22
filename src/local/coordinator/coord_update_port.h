#ifndef COORD_UPDATE_PORT_H
#define COORD_UPDATE_PORT_H

/* The bridge's side of src/local/coordinator/coord_update.h: its TCP port on lwIP,
 * the signature check and the update task. */

#include <stdint.h>

#define COORD_UPDATE_TCP_PORT 47110u

/* Net task, in each pass. Opens the port at the first one, if the image was
 * built with a key (make UPDATE_KEY=...). */
void coord_update_port_poll(uint32_t now_ms);

#endif
