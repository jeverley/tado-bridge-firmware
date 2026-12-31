/* The SX1262 (sx1262.h). "DS" is Semtech's SX1261/2 datasheet, revision 1.2. */
#include "sx1262.h"

#include "log.h"
#include "phy.h"
#include "spi1.h"
#include "timebase.h"

#include "sx126x.h"
#include "sx126x_hal.h"
#include "sx126x_regs.h"

#include <string.h>

#if RADIO_TX_ALLOWED
#error \
    "sending with the SX1262 is not written, and needs the transmit guard first (docs/boards/esp32s3/sx1262.md)"
#endif

/* The longest step is a calibration of 3.5 ms (DS p. 75), after 5 ms for the clock. */
#define BUSY_MAX_US 20000u
#define RESET_US    200u  /* "typically 100 us" (DS p. 50) */
#define BUFFER      256u  /* the chip's; it goes round */
#define LEN_MAX     0x80u /* the longest frame, as on the CC110L (PKTLEN_MAX) */
/* How the board's clock is fed: a TCXO that the chip powers from DIO3
 * (docs/boards/esp32s3/sx1262.md, "Hardware"). 5 ms for it to settle, in steps of 15.625 us. */
#define TCXO_VOLTS SX126X_TCXO_CTRL_1_8V
#define TCXO_STEPS 320u
#define FREQ_REG   0x088Bu /* four bytes; not in the datasheet nor in Semtech's driver */

/* --- Commands ----------------------------------------------------------------------------- */
/* Everything that may go to the chip: to stand by, receive and calibrate, the set-up, to forget
 * events and errors, and to read. Not here, so refused: 83, D1 and D2, which send, and what is not
 * used. */
static const uint8_t allowed[] = {0x80, 0x82, 0x89, 0x98, 0x86, 0x8A, 0x8B, 0x8C,
                                  0x8E, 0x8F, 0x95, 0x97, 0x08, 0x0D, 0x02, 0x07,
                                  0x12, 0x13, 0x14, 0x15, 0x17, 0x1D, 0x1E, 0xC0};

/* Waits until the chip can take a command. BUSY rises up to 0.6 us after one (DS p. 52). */
static bool wait_ready(void) {
    delay_us(1);
    const uint32_t start = timebase_us();
    while (sx1262_board_is_busy()) {
        if (timebase_us() - start > BUSY_MAX_US) {
            return false;
        }
    }
    return true;
}

static bool begin(const uint8_t *command, uint16_t n) {
    if (n == 0 || memchr(allowed, command[0], sizeof allowed) == NULL) {
        return false;
    }
    /* BUSY rises by itself too, when something comes in (DS p. 53), and that starts our interrupt.
     * Once the bus is ours no interrupt comes between this look and the command. */
    for (bool ready = false; !ready;) {
        if (!wait_ready()) {
            return false;
        }
        spi1_select(SPI1_DEV_RADIO);
        ready = !sx1262_board_is_busy();
        if (!ready) {
            spi1_deselect(SPI1_DEV_RADIO);
        }
    }
    for (uint16_t i = 0; i < n; i++) {
        (void)spi1_xfer(command[i]);
    }
    return true;
}

sx126x_hal_status_t sx126x_hal_write(
    const void *ctx, const uint8_t *command, uint16_t n, const uint8_t *data, uint16_t data_n) {
    (void)ctx;
    if (!begin(command, n)) {
        return SX126X_HAL_STATUS_ERROR;
    }
    for (uint16_t i = 0; i < data_n; i++) {
        (void)spi1_xfer(data[i]);
    }
    spi1_deselect(SPI1_DEV_RADIO);
    return SX126X_HAL_STATUS_OK;
}

sx126x_hal_status_t sx126x_hal_read(
    const void *ctx, const uint8_t *command, uint16_t n, uint8_t *data, uint16_t data_n) {
    (void)ctx;
    if (!begin(command, n)) {
        return SX126X_HAL_STATUS_ERROR;
    }
    spi1_read(data, data_n);
    spi1_deselect(SPI1_DEV_RADIO);
    return SX126X_HAL_STATUS_OK;
}

sx126x_hal_status_t sx126x_hal_reset(const void *ctx) {
    (void)ctx;
    sx1262_board_reset(true);
    delay_us(RESET_US);
    sx1262_board_reset(false);
    delay_us(RESET_US); /* until it shows that it is busy */
    return wait_ready() ? SX126X_HAL_STATUS_OK : SX126X_HAL_STATUS_ERROR;
}

sx126x_hal_status_t sx126x_hal_wakeup(const void *ctx) {
    (void)ctx; /* it never sleeps */
    return SX126X_HAL_STATUS_OK;
}

/* --- Set-up ------------------------------------------------------------------------------- */
static const uint8_t sync_word[8] = {0xD3, 0x91, 0xD3, 0x91}; /* docs/radio.md, "PHY" */
static const uint8_t checksum[4]  = {0xFF, 0xFF, 0x80, 0x05}; /* its start and polynomial */
static uint32_t      freq_steps;

/* After each step of the set-up: a wrong bit has not made something else of it, such as "send". */
static bool stands_by(void) {
    sx126x_chip_status_t s;
    return sx126x_get_status(NULL, &s) == SX126X_STATUS_OK
           && s.chip_mode == SX126X_CHIP_MODE_STBY_RC;
}

static bool has_no_error(void) {
    sx126x_errors_mask_t e;
    return sx126x_get_device_errors(NULL, &e) == SX126X_STATUS_OK && e == 0;
}

/* In the order of DS p. 100. DIO2 stays as it is after a reset, low: it would switch the antenna to
 * a transmission. */
static bool set_up(uint32_t hz) {
    /* The least power there is, though nothing is sent: DS table 13-21 and p. 84. */
    const sx126x_pa_cfg_params_t   pa  = {.pa_duty_cycle = 2, .hp_max = 2, .pa_lut = 1};
    const sx126x_mod_params_gfsk_t mod = {.br_in_bps    = 49988,
                                          .fdev_in_hz   = 25390,
                                          .pulse_shape  = SX126X_GFSK_PULSE_SHAPE_BT_05,
                                          .bw_dsb_param = SX126X_GFSK_BW_156200};
    const sx126x_pkt_params_gfsk_t pkt = {
        .preamble_len_in_bits  = 32,
        .preamble_detector     = SX126X_GFSK_PREAMBLE_DETECTOR_MIN_16BITS,
        .sync_word_len_in_bits = 32,
        .address_filtering     = SX126X_GFSK_ADDRESS_FILTERING_DISABLE,
        .header_type           = SX126X_GFSK_PKT_VAR_LEN,
        .pld_len_in_bytes      = LEN_MAX,
        .crc_type              = SX126X_GFSK_CRC_2_BYTES,
        .dc_free               = SX126X_GFSK_DC_FREE_OFF};
    const uint16_t irqs = SX1262_SYNC | SX1262_FRAME;
    freq_steps          = sx126x_convert_freq_in_hz_to_pll_step(hz);
#define DO(call)                                          \
    do {                                                  \
        if ((call) != SX126X_STATUS_OK || !stands_by()) { \
            return false;                                 \
        }                                                 \
    } while (0)
    DO(sx126x_set_standby(NULL, SX126X_STANDBY_CFG_RC));
    /* The chip has calibrated itself without the clock, which is expected (DS p. 57, 82). */
    DO(sx126x_set_dio3_as_tcxo_ctrl(NULL, TCXO_VOLTS, TCXO_STEPS));
    DO(sx126x_clear_device_errors(NULL));
    DO(sx126x_cal(NULL, SX126X_CAL_ALL));
    DO(sx126x_cal_img(NULL, 0xD7, 0xDB)); /* 863 to 870 MHz (DS table 9-2) */
    DO(sx126x_set_pkt_type(NULL, SX126X_PKT_TYPE_GFSK));
    DO(sx126x_set_pa_cfg(NULL, &pa));
    DO(sx126x_set_tx_params(NULL, -9, SX126X_RAMP_200_US));
    DO(sx126x_set_rf_freq_in_pll_steps(NULL, freq_steps));
    DO(sx126x_set_buffer_base_address(NULL, 0, 0));
    DO(sx126x_set_gfsk_mod_params(NULL, &mod));
    DO(sx126x_set_gfsk_pkt_params(NULL, &pkt));
    DO(sx126x_set_gfsk_sync_word(NULL, sync_word, 4));
    DO(sx126x_write_register(NULL, SX126X_REG_CRCSEEDBASEADDRESS, checksum, sizeof checksum));
    DO(sx126x_cfg_rx_boosted(NULL, true)); /* hears more, for a little more power */
    DO(sx126x_set_dio_irq_params(NULL, irqs, irqs, 0, 0));
#undef DO
    return sx126x_set_rx_with_timeout_in_rtc_step(NULL, SX126X_RX_CONTINUOUS) == SX126X_STATUS_OK;
}
_Static_assert(SX126X_REG_CRCPOLYBASEADDRESS == SX126X_REG_CRCSEEDBASEADDRESS + 2, "checksum[]");
_Static_assert(SX1262_SYNC == (int)SX126X_IRQ_SYNC_WORD_VALID
                   && SX1262_FRAME == (int)SX126X_IRQ_RX_DONE,
               "the chip's own bits (DS table 13-29)");

bool sx1262_start(uint32_t hz) {
    bool ok = sx126x_hal_reset(NULL) == SX126X_HAL_STATUS_OK && set_up(hz) && sx1262_is_well();
    ok      = sx1262_is_receiving() && ok;
    if (!ok) {
        sx1262_stop();
    }
    return ok;
}

void sx1262_stop(void) {
    sx1262_board_reset(true);
}

bool sx1262_is_receiving(void) {
    sx126x_chip_status_t s;
    const bool           known = sx126x_get_status(NULL, &s) == SX126X_STATUS_OK;
    if (known && s.chip_mode == SX126X_CHIP_MODE_RX) {
        return true;
    }
    sx1262_stop();
    if (known) {
        LOG("sx1262: in mode %u%s, stopped",
            (unsigned)s.chip_mode,
            s.chip_mode == SX126X_CHIP_MODE_TX ? ", sending" : "");
    }
    return false;
}

bool sx1262_is_well(void) {
    uint8_t back[sizeof sync_word + sizeof checksum], gain;
    _Static_assert(SX126X_REG_SYNCWORDBASEADDRESS == SX126X_REG_CRCSEEDBASEADDRESS + 4, "back[]");
    return sx126x_read_register(NULL, SX126X_REG_CRCSEEDBASEADDRESS, back, sizeof back)
               == SX126X_STATUS_OK
           && memcmp(back, checksum, sizeof checksum) == 0
           && memcmp(back + sizeof checksum, sync_word, sizeof sync_word) == 0
           && sx126x_read_register(NULL, SX126X_REG_RXGAIN, &gain, 1) == SX126X_STATUS_OK
           && gain == 0x96u && has_no_error();
}

/* --- Frames ------------------------------------------------------------------------------- */
bool sx1262_events_get(uint16_t *events) {
    return sx126x_get_irq_status(NULL, events) == SX126X_STATUS_OK;
}
bool sx1262_events_take(uint16_t *events) {
    return sx126x_get_and_clear_irq_status(NULL, events) == SX126X_STATUS_OK;
}

bool sx1262_frame_get(struct sx1262_frame *out) {
    sx126x_rx_buffer_status_t where;
    sx126x_pkt_status_gfsk_t  how;
    if (sx126x_get_rx_buffer_status(NULL, &where) != SX126X_STATUS_OK
        || sx126x_get_gfsk_pkt_status(NULL, &how) != SX126X_STATUS_OK) {
        return false;
    }
    *out = (struct sx1262_frame){
        .len = where.pld_len_in_bytes,
        .at  = where.buffer_start_pointer,
        /* Of this frame, while the event of that name may be another one's. */
        .crc_ok = !how.rx_status.crc_error,
        .dbm    = how.rssi_avg};
    return true;
}

bool sx1262_frame_read(const struct sx1262_frame *f, unsigned from, uint8_t *out, size_t n) {
    while (n != 0) {
        const unsigned at   = (f->at + from) % BUFFER;
        const size_t   part = n < BUFFER - at ? n : BUFFER - at;
        if (sx126x_read_buffer(NULL, (uint8_t)at, out, (uint8_t)part) != SX126X_STATUS_OK) {
            return false;
        }
        out += part;
        from += (unsigned)part;
        n -= part;
    }
    return true;
}

bool sx1262_signal_get(int16_t *dbm) {
    return sx126x_get_rssi_inst(NULL, dbm) == SX126X_STATUS_OK;
}

bool sx1262_frequency_get(uint32_t *set, uint32_t *back) {
    uint8_t b[4];
    if (sx126x_read_register(NULL, FREQ_REG, b, sizeof b) != SX126X_STATUS_OK) {
        return false;
    }
    *set  = freq_steps;
    *back = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
    return true;
}
