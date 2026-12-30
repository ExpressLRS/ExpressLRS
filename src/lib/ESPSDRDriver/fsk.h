/* ELRS 2.4 GHz FSK decoder (K1000 and DK modes: 300 kbps, +-100 kHz) for raw I/Q words at 16 MS/s, integer only.
 * Frame: preamble 0101.. and sync word of 16 bits each, then 14 whitened bytes with ELRS's own error correction.
 * One DFT bin per us (see lora.h) is mixer, filter and decimator at once. */
#pragma once
#include "lora.h"
#include "FEC.h"

#define FSK_US 480u             /* a packet */
#define FSK_DATA 14u

static const lora_rate_t fsk_rate = {1000, 0, 0, 8, 0, 1000};

static void HOT fsk_whiten(uint8_t *data) {                     /* PN9, chip default seed */
    unsigned r = 0x100;
    for (unsigned i = 0; i < FSK_DATA * 8; i++) {
        data[i / 8] ^= (r & 1) << (7 - i % 8);
        r = r >> 1 | ((r ^ r >> 5) & 1) << 8;
    }
}

/* Angle in 1/65536 turn, max error 0.25 degrees */
static inline __attribute__((always_inline)) uint16_t fsk_angle(int32_t x, int32_t y) {
    const uint32_t ax = abs(x), ay = abs(y);
    if (!(ax | ay)) return 0;
    const bool swap = ay > ax;
    const uint32_t r = swap ? (ax << 8) / (ay >> 4 | 1) : (ay << 8) / (ax >> 4 | 1);
    int32_t a = (int32_t)(r * (8192u + (2847u * (4096u - (r > 4096 ? 4096 : r)) >> 12)) >> 12);
    if (swap) a = 16384 - a;
    if (x < 0) a = 32768 - a;
    return (uint16_t)(y < 0 ? -a : a);
}

static inline __attribute__((always_inline)) void fsk_phase(const uint32_t *w, unsigned us, unsigned bin, unsigned r, int32_t *phase) {
    const int32_t c1 = k_cos[bin], s1 = k_cos[(bin + 12) & 15], c2 = k_cos[bin * 2 & 15];
    const int32_t s2 = k_cos[(bin * 2 + 12) & 15], c3 = k_cos[bin * 3 & 15], s3 = k_cos[(bin * 3 + 12) & 15];
    const int32_t dr = bin ? 0 : k_dc_re, di = bin ? 0 : k_dc_im;
    int32_t acc = phase[-1];
    for (const int32_t *end = phase + us; phase != end; w += 16) {
        int32_t x, y, re, im;
        k_fold(w, r, &x, &y);     re = x * 127 - dr;        im = y * 127 - di;
        k_fold(w + 1, r, &x, &y); re += x * c1 + y * s1;    im += y * c1 - x * s1;
        k_fold(w + 2, r, &x, &y); re += x * c2 + y * s2;    im += y * c2 - x * s2;
        k_fold(w + 3, r, &x, &y); re += x * c3 + y * s3;    im += y * c3 - x * s3;
        acc += (int16_t)(fsk_angle(re, im) - acc);
        *phase++ = acc;
    }
}

/* phase[t] = unwrapped phase in us t, going on from phase[-1] */
static void HOT fsk_demod(const uint32_t *w, unsigned us, unsigned bin, int32_t *phase) {
    switch (bin & 3) {              /* four copies so the fold's choice is made at compile time */
    case 0: fsk_phase(w, us, bin, 0, phase); break;
    case 1: fsk_phase(w, us, bin, 1, phase); break;
    case 2: fsk_phase(w, us, bin, 2, phase); break;
    default: fsk_phase(w, us, bin, 3, phase); break;
    }
}

/* Finds the preamble that starts in [from, to) us and has the sync word after it, and reads the bytes that follow.
 * A sync word that begins with 01.. looks like more preamble, so only both together tell where a packet starts.
 * Returns that in 1/12us, a bit being 40 of these, or -1. slope: the frequency error in 1/65536 turn per bit */
static int HOT fsk_decode(const int32_t *phase, unsigned from, unsigned to, unsigned sync, unsigned bytes, uint8_t *data, int32_t *slope) {
    int32_t best = 5000;                                    /* a clean bit moves +-21845 */
    int at = -1;
    const auto P = [&](unsigned q) { return phase[q / 12] + (phase[q / 12 + 1] - phase[q / 12]) * (int32_t)(q % 12) / 12; };
    const auto read = [&](unsigned t, unsigned bits, int32_t mid) {
        unsigned v = 0;
        for (int32_t a = P(t), b; bits--; a = b) {
            b = P(t += 40);
            v = v << 1 | (b - a < mid);                     /* raw samples are mirrored */
        }
        return v;
    };
    for (unsigned t = from * 12; t < to * 12; t += 6) {
        int32_t a = P(t), worst = INT32_MAX;
        const int32_t mid = (P(t + 640) - a) / 16;
        for (unsigned i = 0; i < 16 && worst > best; i++) {
            const int32_t b = P(t + 40 + i * 40), s = i & 1 ? mid - b + a : b - a - mid;
            if (s < worst) worst = s;
            a = b;
        }
        if (worst <= best) continue;
        const unsigned wrong = read(t + 640, 16, mid) ^ sync;
        if (wrong & (wrong - 1)) continue;                  /* one wrong bit is fine */
        best = worst;
        at = t;
        *slope = mid;
    }
    if (at >= 0)
        for (unsigned i = 0; i < bytes; i++) data[i] = read(at + 1280 + i * 320, 8, *slope);
    return at;
}
