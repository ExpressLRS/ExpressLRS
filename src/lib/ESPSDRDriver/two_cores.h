/* The ESP32 and ESP32-S3: core 0 decodes a packet while it comes in, core 1 runs ELRS */
#pragma once
#include <xtensa/xtensa_api.h>

#define CHIPS_MAX 6400u

/* ELRS expects an interrupt on the core of its timer, at the same level so that neither interrupts the other */
static TaskHandle_t handler;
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

static bool handler_begin() {
    return handler || xTaskCreatePinnedToCore(handler_task, "sdrHandler", 4096, NULL, configMAX_PRIORITIES - 1, &handler, 1) == pdPASS;
}

static void deliver(const lora_result_t &r, uint32_t end) {
    memcpy(Radio.RXdataBuffer, r.packet, L.rate->size);
    Radio.LastPacketSNRRaw = constrain(lrintf(r.snr * RADIO_SNR_SCALE), INT8_MIN, INT8_MAX);
    /* Not calibrated, only goes up and down with the signal */
    Radio.LastPacketRSSI = -20 - (int)gain;
    Radio.LastPacketEnd = micros() - (cycles() - end) / CYC_US;
    xTaskNotifyGive(handler);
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

static void receive() {
    uint32_t anchor;
    if (L.rate == &fsk_rate ? fsk_acquire(&anchor) : lora_acquire(&anchor)) L.rate == &fsk_rate ? fsk_track(anchor) : lora_track(anchor);
}
