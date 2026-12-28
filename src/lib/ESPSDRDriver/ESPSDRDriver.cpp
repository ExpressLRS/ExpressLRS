#if defined(RADIO_ESPSDR)
/* Raw I/Q capture registers and receiver setup come from ESPARGOS esp-sdr (GPL-3.0-or-later),
 * https://github.com/ESPARGOS/esp-sdr */
#include "ESPSDRDriver.h"
#include "fsk.h"
#include "lora.h"
#include "OTA.h"
#if defined(PLATFORM_ESP32_S3)
#include "radio_esp32s3.h"
#else
#include "radio_esp32.h"
#endif
#include <esp_intr_alloc.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <xtensa/hal.h>
#include <xtensa/xtensa_api.h>

#define LO_MHZ     2440
#define LO_KHZ     420
#define CYC_SAMPLE (CYC_US / 16)
#define CHIPS_MAX  6400u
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
static TaskHandle_t handler;
static chip_t *chips;
static unsigned gain = 50;
static int32_t conj_now;
static int late_max;

static inline uint32_t cycles() { return xthal_get_ccount(); }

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
    xthal_set_ccompare(1, st.due);      /* also clears the interrupt */
    BaseType_t woken = pdFALSE;
    if (decoder) vTaskNotifyGiveFromISR(decoder, &woken);
    if (woken) portYIELD_FROM_ISR();
}

/* Equal units, so that each is done before its bank is reused */
static void stream_at(uint32_t due, unsigned samples) {
    st.units = samples > 2 * UNIT_MAX ? (samples + UNIT_MAX - 1) / UNIT_MAX + 1 : 2;    /* one more: the last is read sooner */
    st.size = (samples + st.units - 1) / st.units;
    portDISABLE_INTERRUPTS();
    /* A time that has passed would not come again for 18s. Too late is noticed by lora_receive() */
    if ((int32_t)(due - cycles()) < (int32_t)(2 * CYC_US)) due = cycles() + 2 * CYC_US;
    st.due = due;
    st.unit = 0;
    st.state = ST_ARMED;
    xthal_set_ccompare(1, due);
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

/* Lasts 60ms at most, unless the interrupt was late: its time is over then, and comes again only after 18s */
static bool stream_wait() {
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100))) return true;
    stream_stop();
    return false;
}

/* With a link, the packet is on the current channel or, if the TOCK is still to come, on the next */
static unsigned allowed_bins() {
    const auto bin = [](uint32_t freq) { return 1u << (-(int)lroundf(freq * (float)(FREQ_STEP / 1e6) - LO_MHZ - 0.4f) & 15); };
    return Radio.ReplyFreq ? bin(Radio.currFreq) | bin(Radio.ReplyFreq) : 0xffff;
}

/* RAW: from where the recording starts. FULL: measures timing and frequency. FAST: timing only, which every packet
 * needs: ELRS transmitters send up to ~7us early or late */
enum { LORA_RAW, LORA_FULL, LORA_FAST };
static bool HOT lora_receive(int mode, uint32_t at, unsigned count, lora_rx_t *rx) {
    while (st.state == ST_ARMED)
        if (!stream_wait()) return false;
    if (mode == LORA_RAW) at = st.t0 + CYC_US;
    int64_t first = (int64_t)(int32_t)(at - st.t0) * 65536 / (int)CYC_SAMPLE;
    unsigned m = mode == LORA_RAW ? 0 : L.first * L.n;
    unsigned split = mode == LORA_RAW ? count : (LORA_LEAD + 2 + (mode == LORA_FAST ? 0 : L.downs)) * L.n;
    const int32_t begin = (int32_t)((first + (int64_t)m * LORA_STEP_Q16) >> 16);
    if (begin < 0) { stream_stop(); return false; }
    for (unsigned u = 0; u < st.units; u++) {
        const bool final = u + 1 == st.units;
        while (st.unit <= u)        /* symbols take 20 (SF5) or 37us (SF6): done before the banks swap again */
            if ((split != count || mode == LORA_RAW || !lora_decode_symbol(chips, m)) && !stream_wait()) return false;
        const uint32_t *w = BANK(u & 1);
        if (!u) {
            const unsigned from = begin / 16 + 1, us = (split - m) * 16 / 13, room = st.size / 16 - 20 - from, span = us < room ? us : room;
            rx->bin = lora_find_bin(w, from, from + span, span / 12 | 1, allowed_bins());
            lora_channel(rx->bin);
        }
        while (m < count) {
            unsigned end = split;
            if (!final) {
                const int64_t have = ((int64_t)st.edge[u + 1] << 16) - first;
                const unsigned e = have > 0 ? (unsigned)(have / LORA_STEP_Q16) : 0;
                if (e < end) end = e;
            }
            if (end > m) { lora_chips(w, (uint32_t)first, m, end, rx->bin, conj_now, chips); m = end; }
            if (m < split || split == count) break;
            if (mode == LORA_FAST) { rx->late = lora_late(chips); rx->freq = 0; }
            else { lora_offsets(chips, &rx->late, &rx->freq); lora_set_cfo(L.cfo_q8 + rx->freq); }
            if (abs(rx->late) < late_max) first -= (int64_t)rx->late * LORA_STEP_Q16 >> 8;
            m = L.data_at;
            split = count;
            lora_decode_begin();
        }
    }
    return true;
}

static bool config_changed() { return quit || !listening || want_rate != L.rate || want_conj != conj_now; }

static inline int32_t chips_to_cycles(int64_t chips_q8) { return (int32_t)(chips_q8 * LORA_STEP_Q16 * (int)CYC_SAMPLE >> 24); }

static bool lora_acquire(uint32_t *anchor) {
    const unsigned window = 11 * L.n;
    lora_set_cfo(0);
    stream_at(cycles() + (20 + esp_random() % 500) * CYC_US, window * 20 + 64);
    lora_rx_t rx;
    if (!lora_receive(LORA_RAW, 0, window, &rx)) return false;
    const int at = lora_find_sync(chips, window);
    gain_track(BANK(0));
    if (at >= 0) *anchor = st.t0 + CYC_US + chips_to_cycles((int64_t)(at - (int)(LORA_LEAD * L.n)) * 256);
    return at >= 0;
}

static void deliver(const lora_result_t &r, uint32_t end) {
    memcpy(Radio.RXdataBuffer, r.packet, L.rate->size);
    Radio.LastPacketSNRRaw = constrain(lrintf(r.snr * RADIO_SNR_SCALE), INT8_MIN, INT8_MAX);
    /* Not calibrated, only goes up and down with the signal */
    Radio.LastPacketRSSI = -20 - (int)gain;
    Radio.LastPacketEnd = micros() - (cycles() - end) / CYC_US;
    xTaskNotifyGive(handler);
}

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

static void HOT send_chirp(int value, unsigned count, int dir) {
    const int n = L.n, half = 1363149 / n / 2;          /* 812.5kHz is 20.8 tone steps, Q16 */
    for (unsigned i = 0; i < count; i++) {
        send_step(dir * half * (2 * (int)((i + value) & (n - 1)) + 1 - n));
        mod.frac += 5;                                  /* a chip is 295 5/13 cycles */
        mod.at += 295 + (mod.frac >= 13);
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
    for (unsigned i = 0; i < bits * 4; i++) {           /* a bit is 800 cycles */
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

static void lora_track(uint32_t anchor) {
    const lora_rate_t *const R = L.rate;
    const uint32_t period = R->period_us * CYC_US, skip = L.first * L.n;
    const uint32_t start = chips_to_cycles((int64_t)skip * 256) - LEAD, length = chips_to_cycles((int64_t)L.chips * 256);
    const unsigned patience = 300000 / R->period_us + 10;
    static int32_t drift_q8;            /* 1/256 cycle */
    int32_t drift_sum = 0, since = 0;
    bool locked = false;
    unsigned miss = 0;
    lora_rx_t rx = {};
    int mode = LORA_FULL;
    int shift = 0;
    unsigned odds = 0;                  /* goes up with packets that follow a reply, and down with others */

    const auto next = [&]() {
        drift_sum += drift_q8;
        anchor += period + (drift_sum >> 8);
        drift_sum &= 255;
        since++;
    };
    const auto arm = [&]() { stream_at(anchor + shift + start, (L.chips - skip) * 256 / 13 + 21 * 16 + 220); };
    while ((int32_t)(anchor - LEAD - cycles()) < (int32_t)(50 * CYC_US)) next();
    accepted = millis();
    /* A frequency error of f bins makes the first guess f chips late, and that many more at higher spreading factors.
     * Transmitters also restart their clock when they begin binding. The data starts late enough to allow for this */
    late_max = 96 * L.n;
    arm();
    for (unsigned tried = 1; miss < (locked ? patience : 12) && !config_changed() && millis() - accepted < FOREIGN_MS; tried++) {
        const int cfo = L.cfo_q8;
        if (locked) late_max = shift || odds ? 110 * L.n : 2560;    /* up to half a chirp can be told apart: 128 * L.n */
        const bool began = lora_receive(mode, anchor + shift, L.chips, &rx), after_reply = shift;
        odds += after_reply ? odds < 16 : -(odds > 0);
        const bool odd = after_reply && odds < 8;                   /* with 1:2 telemetry there are no others to follow */
        const uint32_t end = anchor + length;
        if (tried % 8 == 0) gain_track(BANK(0));
        const bool reply = reply_due && locked;
        reply_due = false;
        shift = reply ? AFTER_REPLY : 0;
        next();
        if (reply) next();                                          /* the reply takes the place of a packet */
        const auto go_on = [&]() {
            while ((int32_t)(anchor - LEAD - cycles()) < 0) next();
            arm();
        };
        mode = locked && tried % 16 && miss < 10 ? LORA_FAST : LORA_FULL;
        if (!reply) go_on();
        if (!began) { miss++; if (reply) go_on(); continue; }

        lora_result_t r;
        lora_decode(chips, &r);
        const int32_t err = chips_to_cycles(rx.late);
        if ((unsigned)r.errs * 16 < 2u * R->size * R->cr) {
            /* Follow the average timing. Single packets jitter, so gently, but the clocks' drift must be learned */
            const int32_t step = odd ? 0 : locked ? err / 8 : err;
            deliver(r, end - step);
            anchor -= step;
            if (locked && !odd) drift_q8 -= err * 2 / since;
            if (!odd) since = 0;
            lora_set_cfo(cfo + (L.cfo_q8 - cfo) / (locked ? 4 : 1));
            locked = true;
            miss = 0;
        } else {
            miss++;
            const bool sane = abs(rx.late) < late_max && abs(rx.freq) < (int)(24 * L.n);       /* 3 bins in 32: 76kHz */
            if (!locked && sane) anchor -= err;
            if (locked || !sane) lora_set_cfo(cfo);
        }
        if (reply) {
            send_reply(end + Radio.ReplyDelay * CYC_US);
            go_on();
        }
    }
    stream_stop();
}

/* Phases of us microseconds from the start of the recording. That is at most one ring long: reading a unit takes longer
 * than recording one, so no bank may be used twice */
static bool HOT fsk_receive(int32_t *phase, unsigned us) {
    while (st.state == ST_ARMED)
        if (!stream_wait()) return false;
    unsigned bin = 0, t = 0;
    phase[-1] = 0;
    for (unsigned u = 0; u < st.units; u++) {
        while (st.unit <= u)
            if (!stream_wait()) return false;
        const uint32_t *w = BANK(u & 1);
        if (!u) bin = lora_find_bin(w, 20, st.size / 16 - 4, st.size / 200, allowed_bins());
        if (u) {                        /* this one began in the other bank */
            uint32_t both[16];
            for (unsigned i = 0; i < 16; i++) both[i] = BANK((t * 16 + i < st.edge[u]) ^ (u & 1))[t * 16 + i];
            fsk_demod(both, 1, bin, phase + t++);
        }
        const unsigned end = u + 1 < st.units ? st.edge[u + 1] / 16 : us;
        fsk_demod(w + t * 16, end - t, bin, phase + t);
        t = end;
    }
    return true;
}

static bool fsk_acquire(uint32_t *anchor) {
    int32_t *const phase = (int32_t *)chips + 1;
    stream_at(cycles() + (20 + esp_random() % 500) * CYC_US, RING - 32);
    if (!fsk_receive(phase, 500)) return false;
    gain_track(BANK(0));
    const int at = fsk_decode(phase, 1, 390, fsk_sync, 0, NULL, &fsk_slope);
    if (at >= 0) *anchor = st.t0 + at * (CYC_US / 12);
    return at >= 0;
}

static void fsk_track(uint32_t anchor) {
    const uint32_t period = fsk_rate.period_us * CYC_US, lead = 10 * CYC_US;      /* packets come up to 10us early and 15us late */
    int32_t *const phase = (int32_t *)chips + 1;
    unsigned miss = 0;
    const auto arm = [&]() {
        while ((int32_t)(anchor - lead - cycles()) < (int32_t)(4 * CYC_US)) anchor += period;
        stream_at(anchor - lead, RING - 32);
    };
    accepted = millis();
    arm();
    for (unsigned tried = 1; miss < 50 && !config_changed() && millis() - accepted < FOREIGN_MS; tried++) {
        const bool began = fsk_receive(phase, 505);
        const uint32_t t0 = st.t0, start = anchor;
        if (tried % 16 == 0) gain_track(BANK(0));
        const bool reply = reply_due;
        reply_due = false;
        anchor += reply ? 2 * period : period;          /* the reply takes the place of a packet */
        if (!reply) arm();
        lora_result_t r = {};
        uint8_t data[FSK_DATA];
        int32_t slope;
        const int at = began ? fsk_decode(phase, 0, 24, fsk_sync, FSK_DATA, data, &slope) : -1;
        int32_t step = 0;
        if (at >= 0) {
            step = (int32_t)(t0 + at * (CYC_US / 12) - start) / 8;
            anchor += step;
            fsk_slope += (slope - fsk_slope) / 8;
            fsk_whiten(data);
            FECDecode(data, r.packet);
            deliver(r, start + step + FSK_US * CYC_US);
            miss = 0;
        } else miss++;
        if (reply) {
            send_reply(start + step + (FSK_US + Radio.ReplyDelay) * CYC_US);
            arm();
        }
    }
    stream_stop();
}

static void decoder_task(void *) {
    intr_handle_t timer;
    esp_intr_alloc(ETS_INTERNAL_TIMER1_INTR_SOURCE, ESP_INTR_FLAG_LEVEL3 | ESP_INTR_FLAG_IRAM, stream_isr, NULL, &timer);
    while (!quit) {
        const lora_rate_t *const rate = want_rate;
        if (!listening || !rate) { vTaskDelay(1); continue; }
        const bool fsk = rate == &fsk_rate;
        if (fsk) L.rate = rate;
        else if (L.rate != rate) lora_setup(rate);
        conj_now = want_conj;
        uint32_t anchor;
        while (!config_changed()) {
            if (fsk ? fsk_acquire(&anchor) : lora_acquire(&anchor)) fsk ? fsk_track(anchor) : lora_track(anchor);
        }
    }
    esp_intr_free(timer);
    decoder = NULL;
    vTaskDelete(NULL);
}

/* ELRS expects an interrupt on the core of its timer, at the same level so that neither interrupts the other */
static intr_handle_t packet_int;

static void packet_isr(void *) {
    xt_set_intclear(1u << esp_intr_get_intno(packet_int));
    if (listening && Radio.RXdoneCallback(SX12xxDriverCommon::SX12XX_RX_OK)) accepted = millis();
}

/* Only that core itself can raise it */
static void handler_task(void *) {
    esp_intr_alloc(ETS_INTERNAL_SW0_INTR_SOURCE, ESP_INTR_FLAG_LEVEL1, packet_isr, NULL, &packet_int);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        xt_set_intset(1u << esp_intr_get_intno(packet_int));
    }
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
    xTaskCreatePinnedToCore(handler_task, "sdrHandler", 4096, NULL, configMAX_PRIORITIES - 1, &handler, 1);
    xTaskCreatePinnedToCore(decoder_task, "sdrDecoder", 4096, NULL, configMAX_PRIORITIES - 1, (TaskHandle_t *)&decoder, 0);
    if (handler && decoder) return true;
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
        case 1000: TockDelay = 440; ReplyDelay = 600; break;
        case 500: TockDelay = 1250; ReplyDelay = 600; break;    /* 740 */
        case 333: TockDelay = 1400; ReplyDelay = 880; break;    /* 950 */
        case 250: TockDelay = 1700; ReplyDelay = 900; break;    /* 1000 */
        case 150: TockDelay = 1900; ReplyDelay = 1170; break;   /* 1250 */
        default:  TockDelay = 1900; ReplyDelay = 2000; break;   /* 100Hz: over 4200. 50Hz: not measured */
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
