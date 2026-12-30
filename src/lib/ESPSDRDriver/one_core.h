/* The ESP32-C3 has one core, and cannot read the capture memory while recording. So a recording begins only shortly
 * before the data and is taken apart in the gap after the packet, and again after the reply. The rest of the decoding
 * is done during the next recording. ELRS gets the packets at the TOCK they are due at, long after they came in */
#pragma once
#include "chips_packed.h"
#include "device.h"
#include "common.h"
#include "hwTimer.h"

#define CHIPS_MAX 2048u
#define TX_SETUP  (165 * CYC_US)        /* encoding the reply and switching over to the transmitter */

static bool stream_idle() { return st.state == ST_IDLE; }

static bool stream_finished() {
    while (st.state != ST_IDLE)
        if (!stream_wait()) return false;
    if (hwTimer::running && connectionState == disconnected) delay(10);     /* LostConnection() waits for a TOCK */
    return true;
}

static struct {
    lora_result_t r;
    int8_t rssi;
    uint32_t end;
} held[4];
static volatile unsigned held_in, held_out;

static void ICACHE_RAM_ATTR hand_over(const lora_result_t &r, int8_t rssi, uint32_t end) {
    memcpy(Radio.RXdataBuffer, r.packet, L.rate->size);
    Radio.LastPacketSNRRaw = constrain(lrintf(r.snr * RADIO_SNR_SCALE), INT8_MIN, INT8_MAX);
    Radio.LastPacketRSSI = rssi;
    Radio.LastPacketEnd = end;
    if (Radio.RXdoneCallback(SX12xxDriverCommon::SX12XX_RX_OK)) accepted = millis();
}

void ICACHE_RAM_ATTR ESPSDRDriver::HandOver() {
    const uint32_t now = micros();
    const int32_t half = L.rate->period_us / 2;
    while (held_out != held_in) {
        const auto &h = held[held_out % 4];
        const int32_t left = h.end + TockDelay - now;
        if (left > half) return;                /* for the next TOCK */
        held_out = held_out + 1;
        if (left > -half && listening) hand_over(h.r, h.rssi, h.end);
    }
}

static void deliver(const lora_result_t &r, uint32_t end) {
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    const int8_t rssi = -20 - (int)gain;        /* not calibrated, only goes up and down with the signal */
    end = micros() - (cycles() - end) / CYC_US;
    if (hwTimer::running) {
        if (held_in - held_out < 4) {
            held[held_in % 4] = {r, rssi, end};
            held_in = held_in + 1;
        }
        return;
    }
    held_out = held_in;
    if ((r.packet[0] & 3) != PACKET_TYPE_SYNC) return;
    /* This one starts ELRS's timer, with a TOCK right away */
    const int32_t wait = end + Radio.TockDelay - micros();
    if (wait > 1000) vTaskDelay(pdMS_TO_TICKS(wait / 1000));
    while ((int32_t)(end + Radio.TockDelay - micros()) > 0);
    portENTER_CRITICAL(&mux);
    if (listening) hand_over(r, rssi, end);
    portEXIT_CRITICAL(&mux);
}

static bool lora_acquire(uint32_t *anchor) {
    const unsigned window = 11 * L.n, samples = window * 256 / 13 + 64;
    lora_set_cfo(0);
    stream_at(cycles() + (20 + esp_random() % 500) * CYC_US, samples);
    if (!stream_finished()) return false;
    const unsigned bin = lora_find_bin(BANK(0), 2, samples / 16 - 2, 21, allowed_bins());
    lora_channel2(bin);
    lora_chips2(BANK(0), 16 << 16, 0, window, bin, conj_now, chips);
    const int at = lora_find_sync(chips, window);
    gain_track(BANK(0));
    if (at >= 0) *anchor = st.t0 + CYC_US + chips_to_cycles((int64_t)(at - (int)(LORA_LEAD * L.n)) * 256);
    return at >= 0;
}

/* The two known upchirps in front of the data give the timing, and now and then a downchirp the frequency too */
enum { LORA_FULL, LORA_FAST };
static unsigned chips_from(int mode) { return L.data_at - 2 * L.n - (mode == LORA_FULL ? L.n + L.n / 4 : 0); }

static struct { unsigned m, bin; int64_t first; } ex;

static void RAM_CODE extract(unsigned end) {
    while (ex.m < end) {
        const int64_t have = ((int64_t)(st.units > 1 ? st.edge[1] : RING) << 16) - ex.first;
        const unsigned e = have > 0 ? (unsigned)(have / LORA_STEP_Q16) : 0, b = ex.m >= e, stop = !b && e < end ? e : end;
        lora_chips2(BANK(b), (uint32_t)ex.first, ex.m, stop, ex.bin, conj_now, chips);
        ex.m = stop;
    }
}

static int RAM_CODE known_tone(unsigned at, int32_t conj, unsigned count, unsigned value) {
    memset(L.sum, 0, L.n * sizeof(L.sum[0]));
    for (unsigned k = 0; k < count; k++) {
        lora_symbol(chips + at + k * L.n, conj, L.mag);
        for (unsigned i = 0; i < L.n; i++) L.sum[i] += L.mag[(i + value) & (L.n - 1)];
    }
    return lora_tone(L.sum);
}

static bool HOT extract_begin(int mode, bool search, uint32_t at, lora_rx_t *rx) {
    const unsigned n = L.n, up = L.data_at - 2 * n;
    ex.first = (int64_t)(int32_t)(at - st.t0) * 65536 / (int)CYC_SAMPLE;
    ex.m = chips_from(mode);
    const int32_t begin = (int32_t)((ex.first + (int64_t)ex.m * LORA_STEP_Q16) >> 16);
    if (begin < 0) return false;                /* began too late */
    const unsigned from = begin / 16 + 1, span = 2 * n * 16 / 13;
    if (!search && Radio.ReplyFreq) rx->bin = bin_of(Radio.ReplyFreq);    /* saves 0.2ms: at this moment it is this packet's */
    else rx->bin = lora_find_bin(BANK(0), from, from + span, span / 12 | 1, allowed_bins());
    ex.bin = rx->bin;
    lora_channel2(ex.bin);
    extract(L.data_at);
    const int u = known_tone(up, 1, 2, 1);
    rx->late = u;
    rx->freq = 0;
    if (mode == LORA_FULL) {
        const int known = L.cfo_q8;
        lora_set_cfo(-known);
        const int d = known_tone(up - n - n / 4, -1, 1, 0);
        rx->late = (u + d) / 2;
        rx->freq = (u - d) / 2;
        lora_set_cfo(known + rx->freq);
    }
    if (abs(rx->late) < late_max) ex.first -= (int64_t)rx->late * LORA_STEP_Q16 >> 8;
    return true;
}

static void lora_track(uint32_t anchor) {
    const lora_rate_t *const R = L.rate;
    const uint32_t period = R->period_us * CYC_US, length = chips_to_cycles((int64_t)L.chips * 256);
    const unsigned patience = 300000 / R->period_us + 10;
    static int32_t drift_q8;            /* 1/256 cycle */
    int32_t drift_sum = 0, since = 0;
    bool locked = false;
    unsigned miss = 0, odds = 0;        /* odds: goes up with packets that follow a reply, and down with others */
    int mode = LORA_FULL, shift = 0;

    const auto next = [&]() {
        drift_sum += drift_q8;
        anchor += period + (drift_sum >> 8);
        drift_sum &= 255;
        since++;
    };
    const auto start = [&]() { return anchor + shift + chips_to_cycles((int64_t)chips_from(mode) * 256) - LEAD; };
    const auto arm = [&]() {
        while ((int32_t)(start() - 2 * CYC_US - cycles()) < 0) next();
        stream_at(start(), (L.chips - chips_from(mode)) * 256 / 13 + 2 * 20 * 16);
    };

    /* What is left to do with the packet before the one being recorded */
    struct { bool pending, odd; lora_rx_t rx; int cfo; uint32_t end; } was = {};
    const auto finish = [&]() {
        if (!was.pending) return;
        was.pending = false;
        lora_result_t r;
        lora_decode(chips, &r);
        const int32_t err = chips_to_cycles(was.rx.late);
        if ((unsigned)r.errs * 16 < 2u * R->size * R->cr) {
            const int32_t step = was.odd ? 0 : locked ? err / 8 : err;
            anchor -= step;
            if (locked && !was.odd) drift_q8 -= err * 2 / since;
            if (!was.odd) since = 0;
            lora_set_cfo(was.cfo + (L.cfo_q8 - was.cfo) / (locked ? 4 : 1));
            locked = true;
            miss = 0;
            deliver(r, was.end - step);
        } else {
            miss++;
            const bool sane = abs(was.rx.late) < late_max && abs(was.rx.freq) < (int)(24 * L.n);
            if (!locked && sane) anchor -= err;
            if (locked || !sane) lora_set_cfo(was.cfo);
        }
    };

    accepted = millis();
    late_max = 96 * L.n;
    arm();
    for (unsigned tried = 1; miss < (locked ? patience : 12) && !config_changed() && millis() - accepted < FOREIGN_MS; tried++) {
        finish();
        if (!stream_finished()) break;
        reply_due = false;              /* only now can the TOCK come that asks for one */
        const int cfo = L.cfo_q8;
        if (locked) late_max = shift || odds ? 110 * L.n : 2560;
        lora_rx_t rx;
        const bool began = extract_begin(mode, !locked || miss >= 10, anchor + shift, &rx), after_reply = shift;
        const uint32_t end = anchor + length, reply_at = end + Radio.ReplyDelay * CYC_US;
        odds += after_reply ? odds < 16 : -(odds > 0);
        const bool odd = after_reply && odds < 8;                   /* with 1:2 telemetry there are no others to follow */
        if (tried % 8 == 0) gain_track(BANK(0));
        while (began && ex.m < L.chips && !(locked && (int32_t)(reply_at - TX_SETUP - cycles()) < 0)) extract(min(ex.m + 32, L.chips));
        const bool reply = reply_due && locked;
        if (reply) send_reply(reply_at);
        if (began) {
            extract(L.chips);
            lora_decode_begin();
            was = {true, odd, rx, cfo, end};
        } else miss++;
        if (!locked) finish();
        shift = reply ? AFTER_REPLY : 0;
        next();
        if (reply) next();                                          /* the reply takes the place of a packet */
        if (!locked && tried % 2 == 0) next(), next();              /* every other slot is looked at: change to those between */
        mode = locked && tried % 16 && miss < 10 ? LORA_FAST : LORA_FULL;
        arm();
    }
    stream_stop();
}

/* No handler is needed. But there is only a little room for static data below the capture memory */
extern "C" int _bss_end;
static bool handler_begin() { return &_bss_end <= (int *)BANK(0); }

static void receive() {
    uint32_t anchor;
    if (lora_acquire(&anchor)) lora_track(anchor);
}
