#ifndef HK_CONFIG_H
#define HK_CONFIG_H

/* Sizes of a HOMEKIT=1 image (docs/homekit.md "Why this fits the IB01").
 * The ADK's defaults (17 connections, 32 KB buffers, HAP.h:3594-3673) are
 * for a much larger machine. */

/* Concurrent HomeKit connections: one, as stock allows. A home hub keeps
 * it open, so Home Assistant and the Home app away from home go through
 * the hub. When the connection is in use the ADK closes it once it has been
 * idle for 60 s (HAPIPAccessoryServer.c kHAPIPSession_MaxIdleTime) to let
 * another controller in. Each more costs about 3.5 KB of RAM: build with
 * HK_SESSIONS=2 for a hub and Home Assistant side by side. */
#ifndef HK_IP_SESSIONS
#define HK_IP_SESSIONS 1u
#endif

/* A session's receive and send buffers. HAP frames carry at most 1024
 * bytes of payload plus 18 of framing; the largest request a controller
 * sends unencrypted, Pair Setup M3, is about 600 bytes with its HTTP
 * headers [I]. Responses longer than the send buffer go out in parts. */
#define HK_IP_INBOUND  1088u
#define HK_IP_OUTBOUND 1088u
/* Shared by all sessions for one request's work (JSON parsing, the
 * attribute database's response). */
#define HK_IP_SCRATCH 1024u

/* The HAP TCP port. Fixed, so a firewall rule can name it. */
#define HK_TCP_PORT 5001u

#endif
