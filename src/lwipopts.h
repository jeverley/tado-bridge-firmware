#ifndef LWIPOPTS_H
#define LWIPOPTS_H

/* lwIP 2.2.1 (vendor/lwip, tag STABLE-2_2_1_RELEASE) options for the IB01
 * (#13). Only what differs from lwip/opt.h, or what is set on purpose.
 *
 * Threading: NO_SYS. The net task is the only lwIP context: it reads frames
 * from the ENC28J60, calls netif->input, runs sys_check_timeouts(), TLS and
 * the WebSocket client (docs/design.md "Tasks": one medium-priority
 * net task for ENC28J60, lwIP, TLS, WebSocket). Nothing calls lwIP from an
 * interrupt or another task, so no lwIP locking is needed. */

#include <stdint.h>

#ifndef MATTER /* the build option (cmake/CMakeLists.txt); most host tests have none */
#define MATTER 0
#endif

#if HOMEKIT
#include "homekit/hk_config.h"
#endif

#define NO_SYS               1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_TIMERS          1 /* sys_check_timeouts() from the net task loop */
#define LWIP_SOCKET          0
#define LWIP_NETCONN         0

/* Random numbers for the DHCP xid, DNS id and source port, and the first TCP
 * local port: the CTR_DRBG seeded from the PA3 entropy pool (src/rng.h, #14).
 * The net task seeds it before lwip_init(); rng_u32() never returns a weak
 * value (it panics instead). */
uint32_t rng_u32(void);
#define LWIP_RAND() rng_u32()

/* Protocols. IPv4 only: the bridge talks IPv4 to tanoclo (docs/server-api.md);
 * the radio side's IPv6 is handled by our own 6LoWPAN code (docs/design.md
 * "Software stack"). Matter is IPv6 alone (docs/matter.md): then the bridge has
 * an address of its own making for the local network, and one for each network
 * that a router announces. */
#define LWIP_IPV4                1
#define LWIP_IPV6                MATTER
#define LWIP_ARP                 1
#define LWIP_ETHERNET            1
#define LWIP_ICMP                1
#define LWIP_RAW                 0
#define LWIP_UDP                 1
#define LWIP_TCP                 1 /* TLS to tanoclo on port 988 */
#define LWIP_DHCP                1
#define LWIP_DHCP_DOES_ACD_CHECK 1 /* probe the offered address before using it (RFC 5227) */
#define LWIP_DNS                 1
/* With no server the bridge asks a time server, the router's first
 * (src/board/coord_sntp.h): option 42 of the lease. */
#define LWIP_DHCP_GET_NTP_SRV     SERVER_MODE_NONE
#define LWIP_DHCP_MAX_NTP_SERVERS 1
#define LWIP_AUTOIP               0
/* IGMP only for HomeKit's mDNS, for which the ENC28J60 accepts multicast too
 * (src/enc28j60.c MCEN). Otherwise ERXFCON passes unicast and broadcast
 * only. */
#define LWIP_IGMP HOMEKIT
#if MATTER
#define LWIP_IPV6_MLD             1 /* multicast, which IPv6 itself needs too */
#define LWIP_IPV6_AUTOCONFIG      1
#define LWIP_IPV6_REASS           0
#define LWIP_IPV6_FRAG            0
#define LWIP_IPV6_FORWARD         0
#define LWIP_IPV6_NUM_ADDRESSES   4
#define LWIP_ND6_NUM_NEIGHBORS    12 /* five apps, each at up to two addresses, routers */
#define LWIP_ND6_NUM_DESTINATIONS 12
#define LWIP_ND6_NUM_PREFIXES     4
#define LWIP_ND6_NUM_ROUTERS      3
#define LWIP_ND6_QUEUEING         1
#define MEMP_NUM_ND6_QUEUE        4
#define MEMP_NUM_MLD6_GROUP       16 /* one for each address, all nodes, mDNS; 8 groups of zones */
#endif

/* No fragmentation: TCP keeps to the MSS, DNS answers over UDP stay within
 * 512 bytes (RFC 1035 4.2.1), DHCP within 576. Saves the reassembly buffers. */
#define IP_REASSEMBLY 0
#define IP_FRAG       0

#define LWIP_SINGLE_NETIF   1
#define LWIP_NETIF_HOSTNAME 1 /* DHCP option 12, so the lease shows a name */

/* Memory. Static pools and lwIP's own heap in .bss; nothing comes from
 * newlib malloc or the FreeRTOS heap. MEM_SIZE holds transmit pbufs (TCP
 * segments, DHCP and DNS messages, ARP-queued copies); the pool holds
 * received frames, one full frame per buffer. Frames are processed one at a
 * time in the net task and TCP_QUEUE_OOSEQ is off, so few pool buffers are
 * in use at once; the ENC28J60's own 6.5 KB receive ring absorbs bursts, and
 * holds what comes while none is free (src/net_rx.h). */
#define MEM_ALIGNMENT 4
/* HomeKit's responses are copied in as well (src/homekit/hk_tcp.c,
 * TCP_WRITE_FLAG_COPY): up to one send buffer per connection. */
#if HOMEKIT
#define MEM_SIZE (6 * 1024 + HK_IP_SESSIONS * HK_IP_OUTBOUND)
#else
#define MEM_SIZE (6 * 1024)
#endif
#define PBUF_POOL_SIZE 6
#define ETH_PAD_SIZE   2 /* align the IP header to 4 bytes after the 14-byte Ethernet header */
#define MEMP_NUM_PBUF  4
/* DHCP, DNS, one spare; mDNS; the time (SERVER_MODE=none); Matter and its mDNS */
#define MEMP_NUM_UDP_PCB (3 + HOMEKIT + SERVER_MODE_NONE + 2 * MATTER)
/* The server connection and one spare; with no server, the update's
 * (src/update_direct/coord_update_port.c). The page on port 80 takes the
 * spare one (src/web/web_tcp.c). HomeKit adds its own. A listener
 * each for that page, the update and HomeKit. */
#if HOMEKIT
#define MEMP_NUM_TCP_PCB (2 + HK_IP_SESSIONS)
#define MEMP_NUM_TCP_SEG (8 + 4 * HK_IP_SESSIONS)
#else
#ifndef MEMP_NUM_TCP_PCB /* a host test holds its clients in the same pool */
#define MEMP_NUM_TCP_PCB 2
#endif
#define MEMP_NUM_TCP_SEG 8
#endif
/* When all of them are in use, lwIP ends one of lower priority for a new one.
 * The server's has lwIP's usual priority. A local protocol's and the update's
 * have this one, which half-open connections take over from the listener: so
 * they cannot keep the bridge from its server, nor push each other out. The
 * page on port 80 is below it, at TCP_PRIO_MIN. */
#define LOCAL_TCP_PRIO (TCP_PRIO_MIN + 1)
/* With no server the config page is on port 80, beside the update. */
#if STATUS_PAGE + 2 * SERVER_MODE_NONE + HOMEKIT
#define MEMP_NUM_TCP_PCB_LISTEN (STATUS_PAGE + 2 * SERVER_MODE_NONE + HOMEKIT)
#else
#define MEMP_NUM_TCP_PCB_LISTEN 1 /* none listens, but the pool cannot be empty */
#endif
#define MEMP_NUM_ARP_QUEUE 4
#define ARP_TABLE_SIZE     4

/* TCP. Kept as set before TLS, checked on the bench (#17; docs/design.md
 * "RAM measured"): at most 3 of 8 segments in use, no allocation errors. */
#define TCP_MSS            1460
#define TCP_WND            (2 * TCP_MSS)
#define TCP_SND_BUF        (2 * TCP_MSS)
#define TCP_SND_QUEUELEN   8
#define TCP_QUEUE_OOSEQ    0
#define TCP_LISTEN_BACKLOG 1 /* the page keeps the next client waiting (src/web/web_tcp.c) */

/* DNS: servers from DHCP option 6. */
#define DNS_TABLE_SIZE      2
#define DNS_MAX_NAME_LENGTH 64
#define DNS_MAX_SERVERS     2

/* Checksums in software. The ENC28J60's DMA checksum is not used (errata
 * #17, docs/datasheets/enc28j60-errata.txt:356-381). */
#define LWIP_CHKSUM_ALGORITHM 3

#define LWIP_STATS 0

/* mDNS for HomeKit (src/homekit/hk_sd.c): one service, no queries of our
 * own. The responder keeps its state as the interface's client data and
 * runs up to about eight timeouts at once (probing, announcing, its three
 * multicast rate limits, delayed answers; vendor/lwip/src/apps/mdns), and
 * running out of them is a panic, so there are four to spare. */
#define LWIP_MDNS_RESPONDER        HOMEKIT
#define LWIP_MDNS_SEARCH           0
#define MDNS_MAX_SERVICES          1
#define LWIP_NUM_NETIF_CLIENT_DATA HOMEKIT
#define MEMP_NUM_SYS_TIMEOUT       (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 12 * HOMEKIT)

#endif
