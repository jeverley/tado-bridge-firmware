/* The ADK's service discovery (HAPPlatformServiceDiscovery.h) on lwIP's
 * mDNS responder (vendor/lwip/src/apps/mdns), in the net task.
 *
 * The responder needs IGMP and multicast reception: a HOMEKIT=1 image turns
 * both on (src/lwipopts.h, src/enc28j60.c MCEN). It answers for one
 * service, _hap._tcp, whose TXT record the ADK changes as pairings come and
 * go; lwIP asks for the record through txt_fn each time it sends one, so the
 * items are kept here as the ADK last gave them. */
#include "hk_sd.h"

#include "lwip/apps/mdns.h"
#include "lwip/netif.h"

#include <string.h>

/* HAP's TXT items: c#, ff, id, md, pv, s#, sf, ci, sh. Values are short
 * (md, the model name, is the longest). */
#define TXT_ITEMS    10u
#define TXT_ITEM_MAX 64u

struct HAPPlatformServiceDiscovery {
    struct netif *netif;
    bool          netif_added;
    s8_t          slot; /* lwIP's service slot, -1: none */
    uint8_t       n;
    uint8_t       len[TXT_ITEMS];
    char          item[TXT_ITEMS][TXT_ITEM_MAX];
};

static HAPPlatformServiceDiscovery sd = {.slot = -1};

HAPPlatformServiceDiscoveryRef hk_sd_init(struct netif *netif, const char *hostname) {
    sd.netif = netif;
    if (!sd.netif_added) {
        mdns_resp_init();
        if (mdns_resp_add_netif(netif, hostname) != ERR_OK) {
            HAPFatalError();
        }
        sd.netif_added = true;
    }
    return &sd;
}

void hk_sd_netif_changed(void) {
    if (sd.netif_added) {
        mdns_resp_netif_settings_changed(sd.netif); /* a new address: announce again */
    }
}

static void keep_txt(const HAPPlatformServiceDiscoveryTXTRecord *txt, size_t n) {
    HAPPrecondition(n <= TXT_ITEMS);
    sd.n = 0;
    for (size_t i = 0; i < n; i++) {
        size_t klen = strlen(txt[i].key);
        size_t vlen = txt[i].value.numBytes;
        HAPPrecondition(klen + 1u + vlen <= TXT_ITEM_MAX);
        memcpy(sd.item[i], txt[i].key, klen);
        sd.item[i][klen] = '=';
        if (vlen) {
            memcpy(sd.item[i] + klen + 1u, txt[i].value.bytes, vlen);
        }
        sd.len[i] = (uint8_t)(klen + 1u + vlen);
        sd.n++;
    }
}

static void txt_fn(struct mdns_service *service, void *userdata) {
    (void)userdata;
    for (unsigned i = 0; i < sd.n; i++) {
        if (mdns_resp_add_service_txtitem(service, sd.item[i], sd.len[i]) != ERR_OK) {
            return; /* lwIP's TXT buffer is full; the record goes out as far as it fits */
        }
    }
}

void HAPPlatformServiceDiscoveryRegister(HAPPlatformServiceDiscoveryRef        s,
                                         const char                           *name,
                                         const char                           *protocol,
                                         HAPNetworkPort                        port,
                                         HAPPlatformServiceDiscoveryTXTRecord *txtRecords,
                                         size_t                                numTXTRecords) {
    HAPPrecondition(s == &sd && sd.netif_added);
    HAPPrecondition(sd.slot < 0);
    HAPPrecondition(strcmp(protocol, "_hap._tcp") == 0);
    keep_txt(txtRecords, numTXTRecords);
    sd.slot = mdns_resp_add_service(sd.netif, name, "_hap", DNSSD_PROTO_TCP, port, txt_fn, NULL);
    if (sd.slot < 0) {
        HAPFatalError(); /* MDNS_MAX_SERVICES is 1: HomeKit's */
    }
}

void HAPPlatformServiceDiscoveryUpdateTXTRecords(HAPPlatformServiceDiscoveryRef        s,
                                                 HAPPlatformServiceDiscoveryTXTRecord *txtRecords,
                                                 size_t numTXTRecords) {
    HAPPrecondition(s == &sd && sd.slot >= 0);
    keep_txt(txtRecords, numTXTRecords);
    mdns_resp_announce(sd.netif);
}

void HAPPlatformServiceDiscoveryStop(HAPPlatformServiceDiscoveryRef s) {
    HAPPrecondition(s == &sd && sd.slot >= 0);
    (void)mdns_resp_del_service(sd.netif, (u8_t)sd.slot);
    sd.slot = -1;
}
