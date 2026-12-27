/* For test_emulator.sh: the CC110L of the host tests (tests/host/cc110l_chip.h) in
 * place of a CC1101, and what the tests' chip does not have, frames arriving. The
 * radio's code then runs as it is, with its task, its interrupt and the other
 * core reading its queues. What it cannot show is timing: the emulator's is not
 * the board's. The frames are made up (pretend_home.h). */
#include "pretend_chip.h"

#include "board_interface.h"
#include "bridge.h"
#include "bridge_listener.h"
#include "bridge_manage.h"
#include "ccm.h"
#include "coap.h"
#include "link.h"
#include "listener.h"
#include "log.h"
#include "lowpan.h"
#include "mac.h"
#include "pretend_home.h"
#include "radio_pins.h"
#include "relay.h"
#include "spi1.h"

#include "cc110l_chip.h"

#include "esp_intr_alloc.h"
#include "xtensa_api.h"

portMUX_TYPE radio_mux = portMUX_INITIALIZER_UNLOCKED;

/* --- The bus -------------------------------------------------------------------- */
void spi1_init(void) {
    model_init();
}
uint32_t spi1_sck_hz(void) {
    return 6000000u;
}
void spi1_lock(void) {}
void spi1_unlock(void) {}
void spi1_select(enum spi1_dev dev) {
    (void)dev;
    radio_critical_enter();
    model_select();
}
void spi1_deselect(enum spi1_dev dev) {
    (void)dev;
    model_deselect();
    radio_critical_exit();
}
bool spi1_select_from_isr(enum spi1_dev dev) {
    (void)dev;
    if (chip.cs_low) {
        return false;
    }
    model_select();
    return true;
}
void spi1_deselect_from_isr(enum spi1_dev dev) {
    (void)dev;
    model_deselect();
}
uint8_t spi1_xfer(uint8_t out) {
    return model_xfer(out);
}
void spi1_read(uint8_t *dst, size_t n) {
    while (n--) {
        *dst++ = model_xfer(0);
    }
}
bool spi1_miso_high(void) {
    return model_miso_high();
}

/* --- The signal pins --------------------------------------------------------------- */
/* An edge raises one of the processor's own interrupts, at the level that the
 * real pins have. */
#define EDGE_INTR 29 /* "software 1", level 3 */

static volatile bool gdo0, gdo0_edge, gdo2_edge, irqs_on;

static void raise_edge(volatile bool *edge) {
    *edge = true;
    if (irqs_on) {
        xt_set_intset(1u << EDGE_INTR);
    }
}
static void on_edge(void *arg) {
    (void)arg;
    xt_set_intclear(1u << EDGE_INTR);
    if (irqs_on && gdo0_edge) {
        RADIO_GDO0_ISR();
    }
    if (irqs_on && gdo2_edge) {
        RADIO_GDO2_ISR();
    }
}
bool radio_gdo0_is_high(void) {
    return gdo0;
}
void radio_gdo0_irq_clear(void) {
    gdo0_edge = false;
}
void radio_gdo2_irq_clear(void) {
    gdo2_edge = false;
}
void radio_gdo_irqs_forget(void) {
    gdo0_edge = gdo2_edge = false;
}
void radio_gdo_irqs_on(void) {
    irqs_on = true;
}
void radio_gdo_irqs_off(void) {
    irqs_on = false;
}

/* --- The air ------------------------------------------------------------------------- */
static const uint8_t valve[8]    = {3, 0, 0, 0, 0, 0xC5, 0x1B, 0x00}; /* on the air */
static const uint8_t stranger[8] = {9, 0, 0, 0, 0, 0xC5, 0x1B, 0x00};
static bool          all_sent;
static unsigned      lost; /* bytes that found the chip's buffer full, or it not receiving */

static void byte_in(uint8_t b) {
    radio_critical_enter();
    if (chip.st == M_RX && chip.rxn < sizeof chip.rxf) {
        chip.rxf[chip.rxn++] = b;
    } else {
        lost++;
    }
    radio_critical_exit();
}

/* One frame at the real speed, 160 us a byte, in steps of a tick; then a pause. */
void pretend_send(const uint8_t *mac, size_t len, bool crc_ok, unsigned pause_ms) {
    gdo0 = true;
    raise_edge(&gdo0_edge);
    byte_in((uint8_t)len);
    for (size_t i = 0; i < len; i++) {
        if (i % 6u == 5u) {
            vTaskDelay(1);
        }
        byte_in(mac[i]);
    }
    byte_in(chip.rssi);
    byte_in(crc_ok ? 0x80u : 0x00u);
    /* Both at once, as the chip does it: the interrupt sees them in one go. */
    radio_critical_enter();
    gdo0 = false;
    raise_edge(&gdo0_edge);
    if (crc_ok) {
        raise_edge(&gdo2_edge);
    }
    radio_critical_exit();
    vTaskDelay(pdMS_TO_TICKS(pause_ms));
}

static size_t data_frame(uint8_t               out[MAC_FRAME_MAX],
                         const struct ccm_key *key,
                         const uint8_t         to[8],
                         uint8_t               seq,
                         const char *const    *path,
                         const uint8_t        *body,
                         size_t                n) {
    static uint8_t     coap[MAC_FRAME_MAX], dg[MAC_FRAME_MAX];
    struct coap_writer w;
    coap_begin(&w, coap, sizeof coap, COAP_CON, COAP_PUT, seq, (const uint8_t *)"\x0A\x0B", 2);
    for (; *path; path++) {
        coap_option(&w, COAP_OPT_URI_PATH, *path, strlen(*path));
    }
    coap_payload(&w, body, n);
    configASSERT(!w.overflow);
    size_t dl = lowpan_build_udp_ll(dg, sizeof dg, valve, to, 40001, 5683, coap, w.len);
    size_t fl = mac_build_data(key, out, MAC_FRAME_MAX, false, seq, to, valve, seq, dg, dl);
    configASSERT(fl != 0);
    return fl;
}

static void air(void *arg) {
    static const char *const sensor[] = {"d", "VA1234567890", "sen", NULL};
    static const char *const zone[]   = {"h", "424242", "z", "1", "act", NULL};
    static const uint8_t     zeros[16];
    static struct ccm_key    key, other;
    static uint8_t           f[MAC_FRAME_MAX];
    (void)arg;
    ESP_ERROR_CHECK(
        esp_intr_alloc(ETS_INTERNAL_SW1_INTR_SOURCE, ESP_INTR_FLAG_LEVEL3, on_edge, NULL, NULL));
    ccm_set_key(&key, pretend_key);
    ccm_set_key(&other, zeros);
    if (bridge_listener_get()->is_on()) {
        /* Another bridge's network on another channel. The interrupts stay off then. */
        while (!listen_radio_is_receiving()) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        pretend_network_play();
        all_sent = true;
        vTaskDelete(NULL);
    }
    uint8_t bridge[8];
    for (unsigned i = 0; i < 8u; i++) {
        bridge[i] = pretend_bridge[7u - i];
    }
    while (!irqs_on) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelay(pdMS_TO_TICKS(500));

    uint8_t       body[16];
    size_t        n    = 0;
    const uint8_t t[2] = {2153u >> 8, 2153u & 0xFFu}; /* 21.53 C */
    configASSERT(tlv_put(body, sizeof body, &n, 0x012D, t, sizeof t));
    size_t len = data_frame(f, &key, bridge, 1, sensor, body, n);
    pretend_send(f, len, true, 200);
    pretend_send(f, len, true, 200);  /* it had no answer, so again */
    pretend_send(f, len, false, 200); /* and once spoilt */
    len = data_frame(f, &key, stranger, 2, sensor, body, n);
    pretend_send(f, len, true, 200);
    len = data_frame(f, &other, bridge, 3, sensor, body, n);
    pretend_send(f, len, true, 200);
    for (unsigned i = 0; i < 10u; i++) { /* a device being woken, not by us */
        mac_build_wakeup(f, PRETEND_PAN, 4, stranger, (uint16_t)(100u - 10u * i));
        pretend_send(f, MAC_WAKE_LEN, true, 4);
    }
    const uint8_t closed[1] = {0}; /* the valve's opening */
    n                       = 0;
    configASSERT(tlv_put(body, sizeof body, &n, 0x40A0, closed, sizeof closed));
    len = data_frame(f, &key, bridge, 5, zone, body, n);
    pretend_send(f, len, true, 1000);
    all_sent = true;
    vTaskDelete(NULL);
}

/* Called by the radio task: the interrupt has to be on its core. */
void radio_gdo_irqs_setup(void) {
    BaseType_t ok =
        xTaskCreatePinnedToCore(air, "air", 6144, NULL, configMAX_PRIORITIES - 2, NULL, RADIO_CORE);
    configASSERT(ok == pdPASS);
}

void pretend_chip_sent_log(const char *who) {
    LOG("%s: channel %u, transmit commands %u, bytes to send %u, misuse %u, bytes lost %u",
        who,
        chip.reg[CC_CHANNR],
        chip.stx_count,
        chip.tx_fifo_writes,
        chip.misuse + chip.forbidden,
        lost);
}

/* --- What became of it ------------------------------------------------------------------ */
void pretend_chip_poll(void) {
    static uint32_t            ticket;
    static bool                done;
    static TickType_t          since;
    enum bridge_pairing_result rc;
    uint32_t                   secs;
    if (done || !all_sent) {
        return;
    }
    if (bridge_listener_get()->is_on()) {
        done = pretend_network_poll();
        return;
    }
    /* What the last frame said passes through other tasks, which can take a while on a busy
     * computer. After 20 s it is shown as it is. */
    const struct bridge_device *d = bridge_device_get(0);
    if (since == 0) {
        since = xTaskGetTickCount() | 1u;
    }
    if ((d->kind != BRIDGE_KIND_VALVE || d->zone == 0)
        && xTaskGetTickCount() - since < pdMS_TO_TICKS(20000)) {
        return;
    }
    if (ticket == 0) {
        ticket = bridge_pairing_request(true, 60);
        return;
    }
    if (!bridge_pairing_result_take(ticket, &rc, &secs)) {
        return;
    }
    done                       = true;
    const struct link_stats *s = link_stats();
    LOG("air: taken %lu, again %lu, bad crc %lu, not for us %lu, wrong key %lu, bytes lost %u",
        (unsigned long)(s->rx[LINK_RX_FORWARDED] + s->rx[LINK_RX_NOT_RELAYED]),
        (unsigned long)s->rx[LINK_RX_DUPLICATE],
        (unsigned long)s->rx[LINK_RX_BAD_CRC],
        (unsigned long)s->rx[LINK_RX_NOT_FOR_US],
        (unsigned long)s->rx[LINK_RX_MIC_FAIL],
        lost);
    LOG("air: pairing refused %d", (int)(rc == BRIDGE_PAIRING_RX_ONLY));
    pretend_chip_sent_log("air");
    LOG("air: device 0 is %s, in zone %u",
        d->kind == BRIDGE_KIND_VALVE ? "a valve" : "not known",
        (unsigned)d->zone);
    LOG("air: all is received");
}
