#ifndef HAP_CRYPTO_PORT_H
#define HAP_CRYPTO_PORT_H

/* What the ADK's crypto (src/homekit/hap_crypto_mbedtls3.c) needs of the
 * board. */

/* Called before each of pairing's 3072-bit exponentiations. One holds the
 * net task, and with it the housekeeping task that kicks the watchdog, for
 * up to about 1.3 s; the watchdog may fire after 2 s. Returns once the
 * watchdog has just been kicked, within about half a second. */
void hap_crypto_port_pause(void);

/* Called before each curve operation, up to about 0.15 s. Pair verify takes
 * several, and anyone on the network can ask for one after another without
 * being paired. Returns at once unless the last kick is over half a second
 * ago. */
void hap_crypto_port_breathe(void);

#endif
