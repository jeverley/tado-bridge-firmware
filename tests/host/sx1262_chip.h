/* A simulated SX1262, as strict as Semtech's datasheet, revision 1.2 ("DS"): it notes every command
 * that comes while BUSY is high, with a wrong length, in a wrong mode or that it does not know. A
 * frame on the air is only heard by a chip that is set up exactly for tado's radio. */
#ifndef SX1262_CHIP_H
#define SX1262_CHIP_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { M_STBY = 2, M_XOSC = 3, M_FS = 4, M_RX = 5, M_TX = 6, M_SLEEP = 0 }; /* DS table 13-76 */

#define ERR_CLOCK 0x20u
#define NEVER     (UINT64_MAX / 2u)

static struct {
    bool     reset, selected;
    bool     dead, ill; /* BUSY stays high, or it always has an error */
    unsigned mode, n;
    uint8_t  cmd[300];
    uint64_t busy_from, busy_until;
    uint8_t  reg[0x1000], buf[256];
    uint8_t  type, mod[8], pkt[9], pa[4], power[2], clock[4], image[2];
    uint32_t freq;
    uint16_t irq, mask, dio1, errors;
    bool     has_clock, calibrated;
    /* receiving */
    bool     hearing;
    uint8_t  next, len, start, status, dbm_x2;
    unsigned seen[256]; /* commands */
    unsigned misuse, sent;
    uint64_t tx_from, tx_longest;
} chip;

static uint64_t model_now_us;

/* One frame on the air: from the end of its sync word to its own. */
static struct {
    uint64_t sync_us, end_us; /* NEVER: none */
    uint8_t  b[256];
    uint8_t  len;
    bool     crc_ok, synced;
    int      dbm;
    uint32_t hz;
} air = {.sync_us = NEVER, .end_us = NEVER};

/* The chip says each a little late, and the signal takes a while to read as gone. */
static uint32_t late_sync_us, late_end_us, fall_us;
static uint64_t fallen_us;

static void model_edge(void);  /* DIO1 rises */
static void (*air_more)(void); /* a frame has ended */

static void irq_set(uint16_t bits) {
    const bool was = (chip.irq & chip.dio1) != 0;
    chip.irq |= bits & chip.mask;
    if (!chip.selected) { /* it is busy with that for a moment (DS p. 53) */
        chip.busy_from  = model_now_us - 2u;
        chip.busy_until = model_now_us + 10u;
    }
    if (!was && (chip.irq & chip.dio1) != 0) {
        model_edge();
    }
}

static void mode_set(unsigned mode) {
    if (chip.mode == M_TX && mode != M_TX) {
        const uint64_t us = model_now_us - chip.tx_from;
        chip.tx_longest   = us > chip.tx_longest ? us : chip.tx_longest;
    }
    if (mode == M_TX && chip.mode != M_TX) {
        chip.tx_from = model_now_us;
        chip.sent++;
    }
    chip.mode    = mode;
    chip.hearing = false;
}

static bool is_tuned(void) {
    static const uint8_t mod[8] = {0x00, 0x50, 0x04, 0x09, 0x1A, 0x00, 0x67, 0xFF};
    static const uint8_t pkt[9] = {0x00, 0x20, 0x05, 0x20, 0x00, 0x01, 0x80, 0x02, 0x00};
    const int64_t        hz     = (int64_t)chip.freq * 32000000 / (1 << 25);
    return chip.type == 0 && chip.calibrated && memcmp(chip.image, "\xD7\xDB", 2) == 0
           && memcmp(chip.mod, mod, 8) == 0 && memcmp(chip.pkt, pkt, 9) == 0
           && memcmp(chip.reg + 0x6C0, "\xD3\x91\xD3\x91\0\0\0\0", 8) == 0
           && memcmp(chip.reg + 0x6BC, "\xFF\xFF\x80\x05", 4) == 0 && hz - (int64_t)air.hz <= 1
           && (int64_t)air.hz - hz <= 1;
}

static void air_step(void) {
    if (chip.mode == M_TX && model_now_us - chip.tx_from >= (128u + 11u) * 160u) {
        mode_set(M_STBY);
        irq_set(1);
    }
    if (!air.synced && model_now_us >= air.sync_us + late_sync_us) {
        air.synced = true;
        if (chip.mode == M_RX && !chip.reset && is_tuned()) {
            chip.hearing = true;
            irq_set(8);
        }
    }
    if (model_now_us >= air.end_us + late_end_us) {
        if (chip.hearing && air.len <= chip.pkt[6]) {
            chip.start  = chip.next;
            chip.len    = air.len;
            chip.dbm_x2 = (uint8_t)(-2 * air.dbm);
            chip.status = air.crc_ok ? 0x02 : 0x12;
            for (unsigned i = 0; i < air.len; i++) {
                chip.buf[chip.next++] = air.b[i];
            }
            irq_set(air.crc_ok ? 0x02 : 0x42);
        }
        chip.hearing = false;
        fallen_us    = air.end_us + fall_us;
        air.sync_us = air.end_us = NEVER;
        air.synced               = false;
        if (air_more != NULL) {
            air_more();
        }
    }
}
/* The next moment at which something happens by itself. */
static uint64_t air_next(void) {
    return air.sync_us == NEVER ? NEVER
           : !air.synced        ? air.sync_us + late_sync_us
                                : air.end_us + late_end_us;
}
static void model_wait(uint64_t us) {
    const uint64_t until = model_now_us + us;
    for (uint64_t next; (next = air_next()) < until;) {
        model_now_us = next > model_now_us ? next : model_now_us;
        air_step();
    }
    model_now_us = until;
    air_step();
}

static void busy(uint32_t us) {
    chip.busy_from  = model_now_us; /* up to 0.6 us later (DS p. 52) */
    chip.busy_until = model_now_us + us;
}

static void model_reset(bool on) {
    if (on) {
        mode_set(M_SLEEP);
        chip.reset = true;
    } else if (chip.reset) {
        const unsigned misuse = chip.misuse, sent = chip.sent;
        const uint64_t longest = chip.tx_longest;
        const bool     dead = chip.dead, ill = chip.ill;
        unsigned       seen[256];
        memcpy(seen, chip.seen, sizeof seen);
        memset(&chip, 0, sizeof chip);
        memcpy(chip.seen, seen, sizeof seen);
        chip.misuse     = misuse;
        chip.sent       = sent;
        chip.tx_longest = longest;
        chip.dead       = dead;
        chip.ill        = ill;
        chip.mode       = M_STBY;
        chip.type       = 1; /* LoRa */
        chip.errors     = ERR_CLOCK;
        chip.reg[0x8AC] = 0x94;
        chip.next       = 200; /* so that the buffer goes round early */
        busy(3500);
    }
}

static bool model_busy(void) {
    return chip.dead || chip.reset || chip.mode == M_SLEEP
           || (model_now_us >= chip.busy_from + 2u && model_now_us < chip.busy_until);
}

/* --- Commands --------------------------------------------------------------------------------- */
static uint8_t model_xfer(uint8_t out) {
    const unsigned i      = chip.n;
    const uint8_t  op     = i == 0 ? out : chip.cmd[0];
    const uint8_t  status = (uint8_t)(chip.mode << 4);
    if (i == 0) {
        chip.misuse += model_busy() || model_now_us < chip.busy_until;
    }
    model_wait(1);
    if (!chip.selected || chip.reset || i >= sizeof chip.cmd) {
        chip.misuse++;
        return 0xFF;
    }
    chip.cmd[chip.n++] = out;
    const unsigned at  = i < 3 ? 0 : (chip.cmd[1] & 0xFu) << 8 | chip.cmd[2];
    switch (op) {
        case 0x12:
            return i == 2 ? (uint8_t)(chip.irq >> 8) : i == 3 ? (uint8_t)chip.irq : status;
        case 0x13:
            return i == 2 ? chip.len : i == 3 ? chip.start : status;
        case 0x14:
            return i == 2 ? chip.status : i > 2 ? chip.dbm_x2 : status;
        case 0x15:
            return i != 2                                     ? status
                   : chip.hearing || model_now_us < fallen_us ? (uint8_t)(-2 * air.dbm)
                                                              : 220;
        case 0x17:
            return i == 2 ? (uint8_t)(chip.errors >> 8) : i == 3 ? (uint8_t)chip.errors : status;
        case 0x1D:
            return i < 4 ? status : chip.reg[(at + i - 4u) & 0xFFFu];
        case 0x1E:
            return i < 3 ? status : chip.buf[(chip.cmd[1] + i - 3u) & 0xFFu];
        default:
            return status;
    }
}

static void model_select(void) {
    chip.misuse += chip.selected;
    chip.selected = true;
    chip.n        = 0;
}

static void want(bool ok) {
    chip.misuse += !ok;
}

static void model_deselect(void) {
    const uint8_t *p = chip.cmd + 1;
    const unsigned n = chip.n;
    chip.selected    = false;
    if (n == 0) {
        return;
    }
    chip.seen[chip.cmd[0]]++;
    if (chip.cmd[0] < 0x10 || (chip.cmd[0] >= 0x80 && chip.cmd[0] != 0xC0)) {
        busy(2);
    }
    switch (chip.cmd[0]) {
        case 0x80:
            want(n == 2);
            mode_set(p[0] ? M_XOSC : M_STBY);
            break;
        case 0x82:
            want(n == 4 && chip.type == 0 && memcmp(p, "\xFF\xFF\xFF", 3) == 0);
            mode_set(M_RX);
            chip.next = 200;
            busy(chip.has_clock ? 5100 : 100);
            break;
        case 0x83:
        case 0xD1:
        case 0xD2:
            mode_set(M_TX);
            busy(130);
            break;
        case 0x84:
            mode_set(M_SLEEP);
            break;
        case 0x86:
            want(n == 5 && chip.type == 0);
            chip.freq = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
            memcpy(chip.reg + 0x88B, p, 4);
            break;
        case 0x89:
            want(n == 2 && chip.mode == M_STBY); /* DS p. 75 */
            chip.calibrated = p[0] == 0x7F && chip.has_clock;
            memcpy(chip.image, "\xE1\xE9", 2);
            busy(8500);
            break;
        case 0x98:
            want(n == 3 && chip.mode == M_STBY);
            memcpy(chip.image, p, 2);
            busy(1000);
            break;
        case 0x8A:
            want(n == 2 && chip.mode == M_STBY);
            chip.type = p[0];
            break;
        case 0x8B:
            want(n == 9 && chip.type == 0); /* DS p. 100: after the packet type */
            memcpy(chip.mod, p, 8);
            break;
        case 0x8C:
            want(n == 10 && chip.mod[2] != 0); /* and this after the modulation */
            memcpy(chip.pkt, p, 9);
            break;
        case 0x8E:
            want(n == 3);
            memcpy(chip.power, p, 2);
            break;
        case 0x8F:
            want(n == 3);
            break;
        case 0x95:
            want(n == 5 && p[0] <= 4 && p[1] <= 7 && p[2] == 0 && p[3] == 1);
            memcpy(chip.pa, p, 4);
            break;
        case 0x97:
            want(n == 5 && chip.mode == M_STBY && p[0] == 2);
            chip.has_clock = true;
            break;
        case 0x02:
            want(n == 3);
            chip.irq &= (uint16_t) ~(p[0] << 8 | p[1]);
            break;
        case 0x07:
            want(n == 3);
            chip.errors = chip.ill ? 0x40 : 0;
            break;
        case 0x08:
            want(n == 9 && memcmp(p + 4, "\0\0\0\0", 4) == 0); /* DIO2 and DIO3 are in use */
            chip.mask = (uint16_t)(p[0] << 8 | p[1]);
            chip.dio1 = (uint16_t)(p[2] << 8 | p[3]);
            break;
        case 0x0D:
            want(n > 3);
            for (unsigned i = 3; i < n; i++) {
                chip.reg[(((unsigned)p[0] << 8 | p[1]) + i - 3u) & 0xFFFu] = chip.cmd[i];
            }
            break;
        case 0x12:
        case 0x13:
        case 0x17:
            want(n == 4);
            break;
        case 0x14:
            want(n == 5);
            break;
        case 0x15:
            want(n == 3);
            break;
        case 0xC0:
            want(n == 2);
            break;
        case 0x1D:
            want(n > 4);
            break;
        case 0x1E:
            want(n > 3);
            break;
        default:
            chip.misuse++;
    }
}

#endif
