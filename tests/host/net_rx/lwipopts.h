/* The firmware's options, with the number of receive buffers that the test asks for. */
#include "../../../src/lwipopts.h"
#undef PBUF_POOL_SIZE
#define PBUF_POOL_SIZE BUFFERS
