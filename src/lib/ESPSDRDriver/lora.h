/* ELRS 2.4 GHz LoRa decoder (BW 812.5 kHz, long interleaver) for raw I/Q words at 16 MS/s, integer only.
 * Frame facts: Roesler et al. 2026 (SF5/SF6 framing) and github.com/lvttt/LoRa-Long-Interleaver
 *
 * Channels are 1 MHz apart, so with the LO on the channel grid all 80 alias onto the 16 bins of a 16-point DFT.
 * One chip is exactly 256/13 samples, so one such bin per chip mixes, filters and resamples in one step.
 * Critically sampled, a dechirped symbol is a single tone: one N-point FFT. */
#pragma once
#pragma GCC optimize("O3")
#pragma GCC optimize("no-schedule-insns")   /* scheduling before register allocation spills: 340 cycles/chip instead of 255, of 295 available */
#include <esp_attr.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* In RAM: the ESP32-S3 has half the instruction cache of the ESP32, too little for the decoder */
#define RAM_CODE IRAM_ATTR __attribute__((noinline))
#if defined(PLATFORM_ESP32_C3)          /* it has time for this, but no RAM to spare */
#define HOT __attribute__((noinline))
#else
#define HOT RAM_CODE
#endif

#define LORA_RING RING          /* samples; must divide 65536 */

static const DRAM_ATTR int8_t k_cos[16] = {127, 117, 90, 49, 0, -49, -90, -117, -127, -117, -90, -49, 0, 49, 90, 117};

/* Samples 4, 8, 12 apart share DFT twiddles up to a power of i: x + iy = a + (-i)^r b + (-1)^r c + i^r d.
 * Offset-binary fields let I and Q be summed without sign extension. */
static inline __attribute__((always_inline)) void k_fold(const uint32_t *w, unsigned r, int32_t *x, int32_t *y) {
    const uint32_t a = w[0] ^ 0x80200u, b = w[4] ^ 0x80200u, c = w[8] ^ 0x80200u, d = w[12] ^ 0x80200u;
    const int32_t ai = a & 1023, aq = a >> 10 & 1023, bi = b & 1023, bq = b >> 10 & 1023;
    const int32_t ci = c & 1023, cq = c >> 10 & 1023, di = d & 1023, dq = d >> 10 & 1023;
    switch (r) {
    case 0: *x = ai + bi + ci + di - 2048; *y = aq + bq + cq + dq - 2048; break;
    case 1: *x = ai + bq - ci - dq; *y = aq - bi - cq + di; break;
    case 2: *x = ai - bi + ci - di; *y = aq - bq + cq - dq; break;
    default: *x = ai - bq - ci + dq; *y = aq + bi - cq - di; break;
    }
}

/* LO leakage: a constant that lands on bin 0. Learned while other bins carry the packet. */
static int32_t k_dc_re, k_dc_im;

static unsigned HOT lora_find_bin(const uint32_t *w, unsigned from, unsigned to, unsigned step, unsigned allowed) {
    uint32_t e[16] = {0}, best = 0;
    int32_t dr = 0, di = 0, blocks = 0;
    unsigned at = 0;
    for (unsigned t = from; t < to; t += step, blocks++) {
        uint32_t now[16], sum = 1;
        for (unsigned r = 0; r < 4; r++) {
            int32_t x[4], y[4];
            for (unsigned j = 0; j < 4; j++) {
                int32_t u, v;
                k_fold(w + t * 16 + j, r, &u, &v);
                const int32_t co = k_cos[r * j], sn = k_cos[(r * j + 12) & 15];
                x[j] = u * co + v * sn;
                y[j] = v * co - u * sn;
            }
            const int32_t px = x[0] + x[2], py = y[0] + y[2], qx = x[0] - x[2], qy = y[0] - y[2];
            const int32_t rx = x[1] + x[3], ry = y[1] + y[3], sx = x[1] - x[3], sy = y[1] - y[3];
            int32_t X[4] = {px + rx, qx + sy, px - rx, qx - sy}, Y[4] = {py + ry, qy - sx, py - ry, qy + sx};
            if (!r) {
                dr += X[0]; di += Y[0];
                X[0] -= k_dc_re; Y[0] -= k_dc_im;
            }
            for (unsigned m = 0; m < 4; m++) {
                const int32_t a = X[m] >> 9, b = Y[m] >> 9;
                sum += now[r + 4 * m] = a * a + b * b;
            }
        }
        for (unsigned k = 0; k < 16; k++) e[k] += (now[k] << 6) / sum;     /* one vote each: bursts of Wi-Fi are louder */
    }
    for (unsigned k = 0; k < 16; k++)
        if (allowed >> k & 1 && e[k] >= best) { best = e[k]; at = k; }
    if (at && blocks) {
        k_dc_re += (dr / blocks - k_dc_re) / 16;
        k_dc_im += (di / blocks - k_dc_im) / 16;
    }
    return at;
}

typedef struct {
    uint16_t hz, sf, cr, size, preamble;
    uint32_t period_us;
} lora_rate_t;
static const lora_rate_t lora_rates[] = {
    {500, 5, 6, 8, 12, 2000}, {333, 5, 8, 13, 12, 3003}, {250, 6, 8, 8, 14, 4000},
    {150, 7, 8, 8, 12, 6666}, {100, 7, 8, 13, 12, 10000}, {50, 8, 8, 8, 12, 20000},
};
#define LORA_LEAD      2u           /* preamble symbols kept in front of the two sync symbols */
#define LORA_MAX_BYTES 13u
#define LORA_MAX_SYMS  44u
#define LORA_STEP_Q16  1290555u     /* 256/13 samples per chip */

typedef struct { int16_t re, im; } chip_t;

/* On the heap: static data must stay below the capture banks */
typedef struct {
    const lora_rate_t *rate;
    unsigned n, symbols, data_at, chips;
    unsigned first, downs;                  /* timing is measured from symbols [first, LORA_LEAD + 2) and this many downchirps */
    chip_t up[256], tw[256];                /* conj(upchirp) Q14, FFT twiddles Q11 */
    chip_t ref[256];
    int16_t cosine[256];
    int cfo_q8;                             /* the transmitter's frequency error, 1/256 bin */
    uint8_t rev[256];
    uint8_t gray_of[256];                   /* FFT output position -> Gray index of that chirp value */
    uint8_t few[64], few_gray[64];          /* the same for reduced-rate symbols, which use every 4th chirp */
    uint8_t width[LORA_MAX_SYMS];
    uint8_t cw[320], bit[320];              /* transmitted bit -> codeword, bit in it */
    uint8_t book[16], white[LORA_MAX_BYTES];
    struct { int32_t re, im; } z[256];
    int32_t mag[256], sum[256], soft[2 * LORA_MAX_BYTES][8];
    unsigned done, done_bits;
    uint32_t peak, total;                   /* of the full-rate symbols' spectra */
} lora_state_t;
static lora_state_t *lora_state;
#define L (*lora_state)

static void HOT lora_set_cfo(int cfo_q8) {
    L.cfo_q8 = cfo_q8;
    for (unsigned i = 0; i < L.n; i++) {
        const unsigned a = (unsigned)((int32_t)i * cfo_q8 >> L.rate->sf) & 255;
        const int32_t c = L.cosine[a], s = L.cosine[(a + 64) & 255];
        L.ref[i].re = (L.up[i].re * c - L.up[i].im * s) >> 14;
        L.ref[i].im = (L.up[i].re * s + L.up[i].im * c) >> 14;
    }
}

static void lora_setup(const lora_rate_t *r) {
    const unsigned n = 1u << r->sf, words = 2u * r->size, bits = words * r->cr;
    L.rate = r;
    L.n = n;
    for (unsigned i = 0; i < n; i++) {
        const float a = -6.2831853f * ((float)i * i / (2 * n) - i / 2.0f);
        L.up[i].re = (int16_t)lrintf(16383 * cosf(a));
        L.up[i].im = (int16_t)lrintf(16383 * sinf(a));
        unsigned v = 0;
        for (unsigned b = 0; b < r->sf; b++) v |= (i >> b & 1) << (r->sf - 1 - b);
        L.rev[i] = v;
        const unsigned x = (v - 1) & (n - 1), g = x ^ x >> 1;       /* values are sent plus one */
        L.gray_of[i] = g;
        if (!(x & 3)) { L.few[x >> 2] = i; L.few_gray[x >> 2] = g >> 2; }
    }
    for (unsigned i = 0; i < n; i++) {
        L.tw[i].re = (int16_t)lrintf(2047 * cosf(6.2831853f * i / n));
        L.tw[i].im = (int16_t)lrintf(-2047 * sinf(6.2831853f * i / n));
    }
    for (unsigned i = 0; i < 256; i++) L.cosine[i] = (int16_t)lrintf(16383 * cosf(6.2831853f * i / 256));
    lora_set_cfo(0);
    unsigned total = 0;
    for (L.symbols = 0; total < bits; L.symbols++)
        total += L.width[L.symbols] = r->sf >= 7 && L.symbols < 8 ? r->sf - 2 : r->sf;
    for (unsigned t = 0; t < total; t++) {          /* padding repeats the stream, rotated by one codeword */
        L.bit[t] = t % bits / words;
        L.cw[t] = (t % bits % words + (t >= bits)) % words;
    }
    for (unsigned v = 0; v < 16; v++) {
        const unsigned a = v & 1, b = v >> 1 & 1, c = v >> 2 & 1, d = v >> 3;
        L.book[v] = v | (a ^ b ^ c) << 4 | (b ^ c ^ d) << 5 | (a ^ b ^ d) << 6 | (a ^ c ^ d) << 7;
    }
    unsigned s = 0xff;
    for (unsigned i = 0; i < r->size; i++) {
        L.white[i] = s;
        s = (s << 1 & 0xff) | ((s >> 7 ^ s >> 5 ^ s >> 4 ^ s >> 3) & 1);
    }
    /* Long symbols: one of each is strong enough, and more would take so long that the radio laps us */
    L.first = r->sf < 7 ? LORA_LEAD - 1 : LORA_LEAD + 1;
    L.downs = r->sf < 7 ? 2 : 1;
    L.data_at = (LORA_LEAD + 4) * n + n / 4 + (r->sf < 7 ? 2 * n : 0);
    L.chips = L.data_at + L.symbols * n;
}

typedef struct { int32_t c[4], s[4]; } lora_rot_t;
static lora_rot_t lora_rot[16];
static int32_t lora_dc_re, lora_dc_im;

static void HOT lora_channel(unsigned bin) {
    for (unsigned p = 0; p < 16; p++)
        for (unsigned j = 0; j < 4; j++) {
            lora_rot[p].c[j] = k_cos[bin * (p + j) & 15];
            lora_rot[p].s[j] = k_cos[(bin * (p + j) + 12) & 15];
        }
    lora_dc_re = bin ? 0 : k_dc_re;
    lora_dc_im = bin ? 0 : k_dc_im;
}

/* Chips [m, end) from a ring of LORA_RING raw words; chip 0 is at sample first_q16 / 65536 (mod 65536). conj: 1 or -1 */
static inline __attribute__((always_inline)) void lora_chips_r(const uint32_t *ring, uint32_t first_q16, unsigned m,
                                                               unsigned end, unsigned r, int32_t conj, chip_t *out) {
    uint32_t tmp[16], q = first_q16 + m * LORA_STEP_Q16 + 32768;
    const int32_t dcr = lora_dc_re, dci = lora_dc_im;
    for (; m < end; m++, q += LORA_STEP_Q16) {
        const uint32_t at = q >> 16 & (LORA_RING - 1);
        const uint32_t *w = ring + at;
        if (at > LORA_RING - 16) {
            for (unsigned i = 0; i < 16; i++) tmp[i] = ring[(at + i) & (LORA_RING - 1)];
            w = tmp;
        }
        const lora_rot_t *t = &lora_rot[at & 15];
        int32_t x, y, re = -dcr, im = -dci;
        k_fold(w, r, &x, &y);     re += x * t->c[0] + y * t->s[0];    im += y * t->c[0] - x * t->s[0];
        k_fold(w + 1, r, &x, &y); re += x * t->c[1] + y * t->s[1];    im += y * t->c[1] - x * t->s[1];
        k_fold(w + 2, r, &x, &y); re += x * t->c[2] + y * t->s[2];    im += y * t->c[2] - x * t->s[2];
        k_fold(w + 3, r, &x, &y); re += x * t->c[3] + y * t->s[3];    im += y * t->c[3] - x * t->s[3];
        out[m].re = re >> 7;
        out[m].im = (im >> 7) * conj;
    }
}

static void HOT lora_chips(const uint32_t *ring, uint32_t first_q16, unsigned m, unsigned end, unsigned bin,
                       int32_t conj, chip_t *out) {
    switch (bin & 3) {
    case 0: lora_chips_r(ring, first_q16, m, end, 0, conj, out); break;
    case 1: lora_chips_r(ring, first_q16, m, end, 1, conj, out); break;
    case 2: lora_chips_r(ring, first_q16, m, end, 2, conj, out); break;
    default: lora_chips_r(ring, first_q16, m, end, 3, conj, out); break;
    }
}

/* Dechirp the symbol at c into L.z and transform it; output is in bit-reversed order. Radix 4 first, and a
 * radix 2 pass at the end if the spreading factor is odd. conj -1: mirror first, turning down into up. */
static void HOT lora_fft(const chip_t *c, int32_t conj) {
    const unsigned n = L.n;
    for (unsigned i = 0; i < n; i++) {
        const int32_t a = c[i].re, b = c[i].im * conj, p = L.ref[i].re, q = L.ref[i].im;
        L.z[i].re = (a * p - b * q) >> 16;
        L.z[i].im = (a * q + b * p) >> 16;
    }
    unsigned q = n / 4, step = 1;
    for (; q; q >>= 2, step <<= 2) {
        for (unsigned k = 0; k < q; k++) {
            const chip_t w1 = L.tw[k * step], w2 = L.tw[2 * k * step], w3 = L.tw[3 * k * step];
            for (unsigned i = k; i < n; i += 4 * q) {
                const int32_t ar = L.z[i].re, ai = L.z[i].im, br = L.z[i + q].re, bi = L.z[i + q].im;
                const int32_t cr = L.z[i + 2 * q].re, ci = L.z[i + 2 * q].im, dr = L.z[i + 3 * q].re, di = L.z[i + 3 * q].im;
                const int32_t sr = ar + cr, si = ai + ci, tr = br + dr, ti = bi + di;
                const int32_t ur = ar - cr, ui = ai - ci, vr = bi - di, vi = dr - br;
                L.z[i].re = sr + tr;
                L.z[i].im = si + ti;
                const int32_t er = sr - tr, ei = si - ti, fr = ur + vr, fi = ui + vi, gr = ur - vr, gi = ui - vi;
                if (!k) {
                    L.z[i + q].re = er;         L.z[i + q].im = ei;
                    L.z[i + 2 * q].re = fr;     L.z[i + 2 * q].im = fi;
                    L.z[i + 3 * q].re = gr;     L.z[i + 3 * q].im = gi;
                } else {
                    L.z[i + q].re = (er * w2.re - ei * w2.im) >> 11;        L.z[i + q].im = (er * w2.im + ei * w2.re) >> 11;
                    L.z[i + 2 * q].re = (fr * w1.re - fi * w1.im) >> 11;    L.z[i + 2 * q].im = (fr * w1.im + fi * w1.re) >> 11;
                    L.z[i + 3 * q].re = (gr * w3.re - gi * w3.im) >> 11;    L.z[i + 3 * q].im = (gr * w3.im + gi * w3.re) >> 11;
                }
            }
        }
    }
    if (L.rate->sf & 1)
        for (unsigned i = 0; i < n; i += 2) {
            const int32_t ar = L.z[i].re, ai = L.z[i].im, br = L.z[i + 1].re, bi = L.z[i + 1].im;
            L.z[i].re = ar + br;        L.z[i].im = ai + bi;
            L.z[i + 1].re = ar - br;    L.z[i + 1].im = ai - bi;
        }
}

static inline __attribute__((always_inline)) int32_t lora_mag(unsigned i) {
    const int32_t re = L.z[i].re, im = L.z[i].im, a = re < 0 ? -re : re, b = im < 0 ? -im : im;
    return a > b ? a + (b * 3 >> 3) : b + (a * 3 >> 3);
}

static void HOT lora_symbol(const chip_t *c, int32_t conj, int32_t *mag) {
    lora_fft(c, conj);
    for (unsigned i = 0; i < L.n; i++) mag[L.rev[i]] = lora_mag(i);
}

static int HOT lora_peak(const int32_t *mag) {
    uint64_t sum = 0;
    unsigned at = 0;
    for (unsigned i = 0; i < L.n; i++) {
        sum += (uint64_t)((int64_t)mag[i] * mag[i]);
        if (mag[i] > mag[at]) at = i;
    }
    return (uint64_t)((int64_t)mag[at] * mag[at]) * 3 > sum && sum ? (int)at : -1;
}

static int lora_find_sync(const chip_t *c, unsigned count) {
    int32_t *const mag = L.mag;
    const int n = L.n;
    int run = 0, last = -9, base = 0;
    bool aligned = false;
    for (int at = 0; at + 2 * n <= (int)count;) {
        lora_symbol(c + at, 1, mag);
        const int p = lora_peak(mag), rel = (p - base + n) % n;
        if (aligned && p >= 0 && rel >= 7 && rel <= 9) {
            lora_symbol(c + at + n, 1, mag);
            const int next = lora_peak(mag);
            if (next >= 0 && (next - base + n) % n >= 15 && (next - base + n) % n <= 17) return at;
        }
        if (p < 0 || (last >= 0 && (p - last + 1 + n) % n > 2)) { run = 0; aligned = false; }
        last = p;
        if (p >= 0 && ++run == 3 && !aligned) {
            /* The tone says how late the window is (plus a little frequency error, which acts the same) */
            at -= p < n / 2 ? p : p - n;
            if (at < 0) at += n;
            aligned = true;
            last = base = 0;
            continue;
        }
        at += n;
    }
    return -1;
}

typedef struct {
    uint8_t packet[LORA_MAX_BYTES];
    int errs;
    float snr;                              /* dB, in the channel's bandwidth */
} lora_result_t;

typedef struct {
    int bin, late, freq;
} lora_rx_t;

/* Tone of a pure peak between bins, 1/256 bin, signed */
static int HOT lora_tone(const int32_t *mag) {
    const unsigned n = L.n;
    unsigned at = 0;
    for (unsigned i = 0; i < n; i++)
        if (mag[i] > mag[at]) at = i;
    const int32_t l = mag[(at - 1) & (n - 1)], r = mag[(at + 1) & (n - 1)], m = r > l ? r : l;
    const int frac = m ? (int)(((int64_t)m << 8) / ((int64_t)mag[at] + m)) : 0;
    return ((at < n / 2 ? (int)at : (int)at - (int)n) << 8) + (r > l ? frac : -frac);
}

static int HOT lora_late(const chip_t *c) {
    int32_t *const mag = L.mag, *const sum = L.sum;
    const unsigned n = L.n;
    memset(sum, 0, n * sizeof(sum[0]));
    for (unsigned k = L.first; k < LORA_LEAD + 2; k++) {
        lora_symbol(c + k * n, 1, mag);
        const unsigned v = (k - LORA_LEAD + 1) * 8;
        for (unsigned i = 0; i < n; i++) sum[i] += mag[(i + v) & (n - 1)];
    }
    return lora_tone(sum);
}

/* c: a buffer starting LORA_LEAD symbols before the sync word; those before L.first are not used. Up tones read late + freq, mirrored down
 * tones late - freq. A late window splits every chirp into two parts that cancel at half a chip, while a
 * frequency error does not, so the two must be told apart. Results in 1/256 chip and bin; freq is on top
 * of L.cfo_q8. */
static void HOT lora_offsets(const chip_t *c, int *late, int *freq) {
    int32_t *const mag = L.mag, *const sum = L.sum;
    const unsigned n = L.n;
    const int known = L.cfo_q8, up = lora_late(c);
    lora_set_cfo(-known);
    memset(sum, 0, n * sizeof(sum[0]));
    for (unsigned k = 0; k < L.downs; k++) {
        lora_symbol(c + (LORA_LEAD + 2 + k) * n, -1, mag);
        for (unsigned i = 0; i < n; i++) sum[i] += mag[i];
    }
    const int down = lora_tone(sum);
    lora_set_cfo(known);
    *late = (up + down) / 2;
    *freq = (up - down) / 2;
}

static void lora_encode(const uint8_t *packet, uint8_t *values) {
    const unsigned sf = L.rate->sf;
    for (unsigned k = 0, t = 0; k < L.symbols; t += L.width[k++]) {
        unsigned g = 0;
        for (unsigned d = 0; d < L.width[k]; d++) {
            const unsigned c = L.cw[t + d], byte = packet[c / 2] ^ L.white[c / 2];
            g |= (L.book[byte >> (c & 1) * 4 & 15] >> L.bit[t + d] & 1u) << d;
        }
        if (L.width[k] < sf) g = g << 2 | (__builtin_popcount(g) & 1) << 1;
        for (unsigned s = 1; s < sf; s <<= 1) g ^= g >> s;
        values[k] = (g + 1) & (L.n - 1);
    }
}

static void HOT lora_decode_begin() {
    memset(L.soft, 0, sizeof(L.soft));
    L.done = L.done_bits = L.peak = L.total = 0;
}

static bool HOT lora_decode_symbol(const chip_t *c, unsigned have) {
    int32_t *const mag = L.mag, (*const soft)[8] = L.soft;
    const unsigned n = L.n, k = L.done, t = L.done_bits;
    if (k == L.symbols || L.data_at + (k + 1) * n > have) return false;
    lora_fft(c + L.data_at + k * n, 1);
    const unsigned w = L.width[k];
    if (w == L.rate->sf) for (unsigned i = 0; i < n; i++) L.total += mag[L.gray_of[i]] = lora_mag(i);
    else for (unsigned i = 0; i < n / 4; i++) mag[L.few_gray[i]] = lora_mag(L.few[i]);
    /* Top bit: best of each half. Then fold the halves together and go on with the next bit */
    for (unsigned d = w, half = 1u << w >> 1; d--; half >>= 1) {
        int32_t one = 0, zero = 0;
        for (unsigned i = 0; i < half; i++) {
            const int32_t z = mag[i], o = mag[i + half];
            if (z > zero) zero = z;
            if (o > one) one = o;
            if (o > z) mag[i] = o;
        }
        soft[L.cw[t + d]][L.bit[t + d]] += (one - zero) >> 2;
        if (half == n / 2) L.peak += one > zero ? one : zero;
    }
    L.done++;
    L.done_bits += w;
    return true;
}

/* Finish what lora_decode_begin() began. c: L.chips chips, starting LORA_LEAD symbols before the sync word, less
 * than half a chip off */
static void HOT lora_decode(const chip_t *c, lora_result_t *out) {
    int32_t (*const soft)[8] = L.soft;
    while (lora_decode_symbol(c, L.chips));
    out->errs = 0;
    memset(out->packet, 0, sizeof(out->packet));
    for (unsigned k = 0; k < 2u * L.rate->size; k++) {
        int32_t best = INT32_MIN;
        unsigned v = 0, hard = 0;
        for (unsigned i = 0; i < 8; i++) {          /* 15 - i has the inverse codeword */
            int32_t s = 0;
            for (unsigned b = 0; b < L.rate->cr; b++) s += L.book[i] >> b & 1 ? soft[k][b] : -soft[k][b];
            if (s > best) { best = s; v = i; }
            if (-s > best) { best = -s; v = 15 - i; }
        }
        for (unsigned b = 0; b < L.rate->cr; b++) hard |= (soft[k][b] > 0) << b;
        out->errs += __builtin_popcount(hard ^ (L.book[v] & ((1u << L.rate->cr) - 1)));
        out->packet[k / 2] |= v << (k & 1) * 4;
    }
    for (unsigned i = 0; i < L.rate->size; i++) out->packet[i] ^= L.white[i];
    /* The other bins hold the noise. Its average magnitude is 1.05dB below its power */
    const float noise = (float)(L.total - L.peak) / (L.n - 1) + 1;
    out->snr = 20 * log10f((L.peak + 1) / noise) - 10 * log10f(L.n) - 1.05f;
}

