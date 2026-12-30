#if defined(RADIO_ESPSDR)
/* Raw I/Q capture registers and receiver setup come from ESPARGOS esp-sdr (GPL-3.0-or-later),
 * https://github.com/ESPARGOS/esp-sdr */
#include "ESPSDRDriver.h"
#include "OTA.h"
#if defined(PLATFORM_ESP32_S3)
#include "radio_esp32s3.h"
#elif defined(PLATFORM_ESP32_C3)
#include "radio_esp32c3.h"
#else
#include "radio_esp32.h"
#endif
#include "fsk.h"
#include "lora.h"
#include <esp_intr_alloc.h>
#include <esp_random.h>
#include <esp_wifi.h>

#define LO_MHZ     2440
#define LO_KHZ     420
#define CYC_SAMPLE (CYC_US / 16)
#define LEAD       (20 * CYC_US)
#define AFTER_REPLY (-12 * (int)CYC_US)
#define FOREIGN_MS 8000

extern ESPSDRDriver Radio;

static const lora_rate_t *volatile want_rate;
static volatile int32_t want_conj;
static volatile uint32_t fsk_sync;
static volatile bool listening, quit;
static volatile uint32_t accepted;
static TaskHandle_t volatile decoder;
static chip_t *chips;
static unsigned gain = 50;
static int32_t conj_now;
static int late_max;

/* The radio runs on in its ring while the banks swap under it every st.size samples.
 * Sample numbers count from the start and are also the ring position (mod RING). */
enum { ST_IDLE, ST_ARMED, ST_RUN };
static struct {
    volatile uint32_t state, t0;
    volatile unsigned unit;
    unsigned units, size;
    uint32_t due;
    uint32_t edge[24];
} st;

static void IRAM_ATTR stream_isr(void *) {
    if (st.state == ST_ARMED) {
        dump_run();
        st.t0 = st.due = cycles();
        st.edge[0] = 0;
        st.unit = 0;
        st.state = ST_RUN;
    } else if (st.state == ST_RUN && st.unit + 1 < st.units) {
        const uint32_t at = REG_READ(DUMP_INDEX), b = st.edge[st.unit];
        dump_bank(~st.unit & 1);
        st.edge[st.unit + 1] = b + ((at - b) & (RING - 1));
        st.unit = st.unit + 1;
    } else if (st.state == ST_RUN) {
        dump_stop();
        st.unit = st.units;
        st.state = ST_IDLE;
    }
    st.due += st.size * CYC_SAMPLE;
    timer_set(st.due);
    BaseType_t woken = pdFALSE;
    if (decoder) vTaskNotifyGiveFromISR(decoder, &woken);
    if (woken) portYIELD_FROM_ISR();
}

/* Equal units, so that each is done before its bank is reused */
static void stream_at(uint32_t due, unsigned samples) {
    st.units = units_for(samples);
    st.size = (samples + st.units - 1) / st.units;
    portDISABLE_INTERRUPTS();
    /* A time that has passed would not come again for 18s. Too late is noticed by lora_receive() */
    if ((int32_t)(due - cycles()) < (int32_t)(2 * CYC_US)) due = cycles() + 2 * CYC_US;
    st.due = due;
    st.unit = 0;
    st.state = ST_ARMED;
    timer_set(due);
    portENABLE_INTERRUPTS();
}

static void stream_stop() {
    portDISABLE_INTERRUPTS();
    st.state = ST_IDLE;
    dump_stop();
    portENABLE_INTERRUPTS();
}

static void gain_track(const uint32_t *iq) {
    unsigned peak = 0;
    for (unsigned i = 0; i < st.size; i += 61) {        /* what lies beyond can be from an old recording */
        const int v = abs((int32_t)(iq[i] << 22) >> 22);
        if ((unsigned)v > peak) peak = v;
    }
    const unsigned g = peak > 440 && gain > 2 ? gain - 2 : peak < 100 && gain < GAIN_MAX ? gain + 1 : gain;
    if (g != gain) radio_gain(gain = g);
}

/* With a link, the packet is on the current channel or, if the TOCK is still to come, on the next */
static unsigned bin_of(uint32_t freq) { return -(int)lroundf(freq * (float)(FREQ_STEP / 1e6) - LO_MHZ - 0.4f) & 15; }
static unsigned allowed_bins() { return Radio.ReplyFreq ? 1u << bin_of(Radio.currFreq) | 1u << bin_of(Radio.ReplyFreq) : 0xffff; }

/* Lasts 60ms at most, unless the interrupt was late: its time is over then, and comes again only after 18s */
static bool stream_wait() {
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100))) return true;
    stream_stop();
    return false;
}

static bool config_changed() { return quit || !listening || want_rate != L.rate || want_conj != conj_now; }

static inline int32_t chips_to_cycles(int64_t chips_q8) { return (int32_t)(chips_q8 * LORA_STEP_Q16 * (int)CYC_SAMPLE >> 24); }

static int32_t fsk_slope;
static volatile bool reply_due;
static uint8_t reply_packet[LORA_MAX_BYTES];
static volatile int reply_mhz;                  /* from the LO */

static struct { uint32_t at, frac; int32_t error, offset; } mod;

/* Goes on with the tone step that brings the phase closest to where it should be by the next call */
static inline __attribute__((always_inline)) void send_step(int32_t frequency) {
    mod.error += mod.offset + frequency;
    const int step = (mod.error + 32768) >> 16;
    mod.error -= step * 65536;
    while ((int32_t)(cycles() - mod.at) < 0);
    tone(step);
}

static void RAM_CODE send_chirp(int value, unsigned count, int dir) {
    const int n = L.n, half = 1363149 / n / 2;          /* 812.5kHz is 20.8 tone steps, Q16 */
    for (unsigned i = 0; i < count; i++) {
        send_step(dir * half * (2 * (int)((i + value) & (n - 1)) + 1 - n));
        mod.frac += CYC_US * 16 % 13;                   /* a chip is 16/13us */
        mod.at += CYC_US * 16 / 13 + (mod.frac >= 13);
        if (mod.frac >= 13) mod.frac -= 13;
    }
}

static void send_chirps(const uint8_t *values, int up) {
    for (unsigned i = 0; i < L.rate->preamble; i++) send_chirp(0, L.n, up);
    send_chirp(8, L.n, up);
    send_chirp(16, L.n, up);
    send_chirp(0, 2 * L.n + L.n / 4, -up);
    if (L.rate->sf < 7) send_chirp(1, L.n, up), send_chirp(1, L.n, up);
    for (unsigned k = 0; k < L.symbols; k++) send_chirp(values[k], L.n, up);
}

static void HOT send_bits(const uint8_t *data, unsigned bits) {
    for (unsigned i = 0; i < bits * 4; i++) {           /* a bit is 800 cycles at 240MHz */
        send_step(data[i / 32] >> (7 - i / 4 % 8) & 1 ? 167772 : -167772);      /* 100kHz is 2.56 tone steps, Q16 */
        mod.at += 200;
    }
}

static bool send_reply(uint32_t at) {
    const bool fsk = L.rate == &fsk_rate;
    uint8_t frame[4 + FSK_DATA] = {0x55, 0x55, (uint8_t)(fsk_sync >> 8), (uint8_t)fsk_sync};
    uint8_t values[LORA_MAX_SYMS];
    if (fsk) {
        FECEncode(reply_packet, frame + 4);
        fsk_whiten(frame + 4);
    } else
        lora_encode(reply_packet, values);
    /* Raw samples are mirrored, so with conj_now -1 chirps and frequency error are the way they are on the air */
    const int up = -conj_now;
    const float cfo = fsk ? fsk_slope * -300000.0f / 65536 : up * L.cfo_q8 * 812500.0f / 256 / L.n;
    mod.offset = (int32_t)((reply_mhz * 1e6f + cfo) * (65536 / TONE_HZ));
    mod.error = mod.frac = 0;
    mod.at = at;
    radio_tx(true);
    const bool in_time = (int32_t)(at - cycles()) > 0;
    if (in_time) {
        portDISABLE_INTERRUPTS();
        if (fsk) send_bits(frame, sizeof(frame) * 8);
        else send_chirps(values, up);
        while ((int32_t)(cycles() - mod.at) < 0);
        tone_off();
        portENABLE_INTERRUPTS();
    }
    radio_tx(false);
    radio_gain(gain);           /* pbus_workmode has handed it back to the automatic gain control */
    return in_time;
}

#if defined(PLATFORM_ESP32_C3)
#include "one_core.h"
#else
#include "two_cores.h"
#endif

static void decoder_task(void *) {
    timer_begin();
    while (!quit) {
        const lora_rate_t *const rate = want_rate;
        if (!listening || !rate) { vTaskDelay(1); continue; }
        if (rate == &fsk_rate) L.rate = rate;
        else if (L.rate != rate) lora_setup(rate);
        conj_now = want_conj;
        while (!config_changed()) receive();
    }
    timer_end();
    decoder = NULL;
    vTaskDelete(NULL);
}

/* For good: Wi-Fi gets the radio, and the memory without which the web server cannot start and does not say so */
static bool ended;
static void give_back() {
    esp_wifi_stop();
    esp_wifi_deinit();
    free(chips);
    free(lora_state);
    chips = NULL;
    lora_state = NULL;
    heap_caps_add_region((intptr_t)BANK(0), (intptr_t)(BANK(1) + RING));
    ended = true;
}

bool ESPSDRDriver::Begin() {
    if (ended) return false;
    if (chips) return true;
    chips = (chip_t *)malloc(CHIPS_MAX * sizeof(chip_t));
    lora_state = (lora_state_t *)calloc(1, sizeof(lora_state_t));
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    /* It never sends or receives anything, so spare the memory */
    cfg.static_rx_buf_num = 2;
    cfg.tx_buf_type = 1;                /* dynamic */
    cfg.static_tx_buf_num = 0;
    cfg.dynamic_tx_buf_num = 16;
    cfg.ampdu_rx_enable = cfg.ampdu_tx_enable = 0;
    if (!chips || !lora_state || esp_wifi_init(&cfg) != ESP_OK || esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK || esp_wifi_start() != ESP_OK) {
        give_back();
        return false;
    }
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    radio_setup(LO_MHZ, LO_KHZ);
    radio_gain(gain);
    delay(3);
    capture_init();
    processingPacketRadio = strongestReceivingRadio = SX12XX_Radio_1;
    xTaskCreatePinnedToCore(decoder_task, "sdrDecoder", 4096, NULL, configMAX_PRIORITIES - 1, (TaskHandle_t *)&decoder, 0);
    if (decoder && handler_begin()) return true;
    End();
    return false;
}

void ESPSDRDriver::End() {
    RemoveCallbacks();
    if (!chips) return;
    listening = false;
    quit = true;
    while (decoder) delay(1);
    radio_restore();
    esp_wifi_set_promiscuous(false);
    give_back();
}

void ESPSDRDriver::Config(uint8_t bw, uint8_t sf, uint8_t cr, uint32_t freq, uint8_t PreambleLength, bool InvertIQ,
                          uint8_t _PayloadLength, uint32_t uidSeed, uint16_t, RadioBandMod::Combined modulation) {
    PayloadLength = _PayloadLength;
    IQinverted = InvertIQ;
    currFreq = freq;
    ReplyFreq = 0;
    const lora_rate_t *found = NULL;
    if (RadioBandMod::isLoRa(modulation))
        for (const lora_rate_t &r : lora_rates)
            if (r.sf == sf >> 4 && r.size == _PayloadLength) found = &r;
    if (RadioBandMod::isGFSK(modulation)) found = &fsk_rate;
    fsk_sync = ((uidSeed ^ OTA_VERSION_ID) & 255) << 8 | (uidSeed >> 8 & 255);     /* UID[5], UID[4] */
    want_conj = InvertIQ ? -1 : 1;
    if (found) {
        switch (found->hz) {
#if defined(PLATFORM_ESP32_C3)
        case 500: TockDelay = 4250; ReplyDelay = 600; break;    /* 3550 */
        case 250: TockDelay = 8500; ReplyDelay = 900; break;    /* 6400 */
        default: found = NULL;
#else
        case 1000: TockDelay = 440; ReplyDelay = 600; break;
        case 500: TockDelay = 1250; ReplyDelay = 600; break;    /* 740 */
        case 333: TockDelay = 1400; ReplyDelay = 880; break;    /* 950 */
        case 250: TockDelay = 1700; ReplyDelay = 900; break;    /* 1000 */
        case 150: TockDelay = 1900; ReplyDelay = 1170; break;   /* 1250 */
        default:  TockDelay = 1900; ReplyDelay = 2000; break;   /* 100Hz: over 4200. 50Hz: not measured */
#endif
        }
    }
    want_rate = found;
}

void ICACHE_RAM_ATTR ESPSDRDriver::TXnb(uint8_t *data, bool, uint8_t *, SX12XX_Radio_Number_t radioNumber) {
    if (radioNumber == SX12XX_Radio_NONE) return;
    memcpy(reply_packet, data, PayloadLength);
    reply_mhz = (int)lround(ReplyFreq * FREQ_STEP / 1e6 - LO_MHZ - 0.4);
    reply_due = true;
}

void ICACHE_RAM_ATTR ESPSDRDriver::SetTxIdleMode() { listening = false; }
void ICACHE_RAM_ATTR ESPSDRDriver::RXnb() { listening = true; }
#endif
