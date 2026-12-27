#include "matter_lwip.h"

#include "matter_port.h"

#include "lwip/mld6.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"

#include <string.h>

static struct netif   *nif;
static struct udp_pcb *messages, *mdns;
static uint8_t         states[LWIP_IPV6_NUM_ADDRESSES];

/* Questions of the home network alone: the answer to any other would go out of it. */
static bool is_near(const ip_addr_t *from) {
    const ip6_addr_t *ip = ip_2_ip6(from);
    bool              is = ip6_addr_islinklocal(ip);
    for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
        is |= ip6_addr_isvalid(netif_ip6_addr_state(nif, i))
              && ip6_addr_netcmp_zoneless(ip, netif_ip6_addr(nif, i));
    }
    return is;
}

static void
received(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *from, u16_t port) {
    (void)arg;
    struct matter_addr a;
    if (IP_IS_V6(from) && p->tot_len <= MATTER_MTU) {
        memcpy(a.ip, ip_2_ip6(from)->addr, sizeof a.ip);
        a.port = port;
        /* One Ethernet frame is one buffer (PBUF_POOL_BUFSIZE), so the
         * datagram is in one piece. */
        if (p->next == NULL) {
            if (pcb == mdns) {
                if (is_near(from)) {
                    matter_mdns_receive(&a, p->payload, p->len);
                }
            } else {
                (void)matter_receive(&a, p->payload, p->len);
            }
        }
    }
    pbuf_free(p);
}

static struct udp_pcb *port_open(uint16_t port) {
    struct udp_pcb *u = udp_new_ip_type(IPADDR_TYPE_V6);
    if (u == NULL || udp_bind(u, IP6_ADDR_ANY, port) != ERR_OK) {
        return NULL;
    }
    udp_bind_netif(u, nif);
    udp_recv(u, received, NULL);
    return u;
}

/* Those that messages to groups come to, and that lwIP has joined. Others it has are not
 * Matter's: they begin otherwise. */
static bool is_group(const ip6_addr_t *a) {
    return a->addr[0] == PP_HTONL(0xff350040);
}

void matter_port_groups_changed(void) {
    ip6_addr_t        is;
    uint8_t           ip[16];
    struct mld_group *next;
    if (nif == NULL) {
        return;
    }
    ip6_addr_set_zero(&is);
    for (struct mld_group *g = netif_mld6_data(nif); g != NULL; g = next) {
        bool wanted = !is_group(&g->group_address);
        next        = g->next;
        is          = g->group_address;
        for (unsigned i = 0; !wanted && matter_group_address(i, ip); i++) {
            wanted = memcmp(g->group_address.addr, ip, sizeof ip) == 0;
        }
        if (!wanted) {
            (void)mld6_leavegroup_netif(nif, &is);
        }
    }
    for (unsigned i = 0; matter_group_address(i, ip); i++) {
        memcpy(is.addr, ip, sizeof ip);
        ip6_addr_assign_zone(&is, IP6_MULTICAST, nif);
        if (mld6_lookfor_group(nif, &is) == NULL) {
            (void)mld6_joingroup_netif(nif, &is); /* there is a place for each */
        }
    }
}

bool matter_lwip_init(struct netif *netif) {
    ip6_addr_t group;
    nif      = netif;
    messages = port_open(MATTER_PORT);
    mdns     = port_open(MATTER_PORT_MDNS);
    IP6_ADDR(&group, PP_HTONL(0xff020000), 0, 0, PP_HTONL(0xfb));
    ip6_addr_assign_zone(&group, IP6_MULTICAST, nif);
    if (mdns != NULL) {
        udp_set_multicast_ttl(mdns, 255); /* RFC 6762 11 */
    }
    return messages != NULL && mdns != NULL && mld6_joingroup_netif(nif, &group) == ERR_OK;
}

void matter_lwip_poll(void) {
    bool changed = false;
    for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
        uint8_t is = ip6_addr_isvalid(netif_ip6_addr_state(nif, i)) ? 1u : 0u;
        changed |= is != states[i];
        states[i] = is;
    }
    if (changed) {
        matter_address_changed();
    }
}

bool matter_port_address(unsigned i, uint8_t ip[16]) {
    for (int k = 0; k < LWIP_IPV6_NUM_ADDRESSES; k++) {
        if (ip6_addr_isvalid(netif_ip6_addr_state(nif, k)) && i-- == 0u) {
            memcpy(ip, netif_ip6_addr(nif, k)->addr, 16);
            return true;
        }
    }
    return false;
}

void matter_port_mac(uint8_t mac[6]) {
    memcpy(mac, nif->hwaddr, 6);
}

void matter_port_send(const struct matter_addr *to, bool from_mdns, const void *data, size_t n) {
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (p == NULL) {
        return;
    }
    ip_addr_t a;
    IP_SET_TYPE_VAL(a, IPADDR_TYPE_V6);
    memcpy(ip_2_ip6(&a)->addr, to->ip, 16);
    ip6_addr_clear_zone(ip_2_ip6(&a));
    ip6_addr_assign_zone(ip_2_ip6(&a), IP6_UNKNOWN, nif);
    if (pbuf_take(p, data, (u16_t)n) == ERR_OK) {
        (void)udp_sendto_if(from_mdns ? mdns : messages, p, &a, to->port, nif);
    }
    pbuf_free(p);
}
