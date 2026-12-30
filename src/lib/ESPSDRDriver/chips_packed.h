#pragma once
#include "lora.h"

/* Same as lora_chips(), with I and Q of four samples summed in one register: Q loses its two lowest bits to make room */
#define PK(i) ((w[i] ^ 0x80200u) & 0xff3ffu)
static inline __attribute__((always_inline)) void k_fold2(const uint32_t *w, unsigned r, int32_t *x, int32_t *y) {
    const int32_t a = PK(0), b = PK(4), c = PK(8), d = PK(12);
    if (r == 0) { const int32_t s = a + b + c + d; *x = s & 4095; *y = s >> 10; }
    else if (r == 2) { const int32_t s = a - b + c - d; *x = s << 20 >> 20; *y = s >> 10; }
    else {
        const int32_t s = a - c, t = r == 1 ? b - d : d - b;
        const int32_t si = s << 20 >> 20, sq = s >> 10, ti = t << 20 >> 20, tq = t >> 10;
        *x = si + tq; *y = sq - ti;
    }
}
static struct { int32_t c, s; } rot2[16];
static int32_t tw2[6], off_re, off_im;
static void RAM_CODE lora_channel2(unsigned bin) {
    for (unsigned p = 0; p < 16; p++) { rot2[p].c = k_cos[bin * p & 15]; rot2[p].s = k_cos[(bin * p + 12) & 15]; }
    off_re = off_im = 0;
    for (unsigned j = 0; j < 4; j++) {
        const int32_t c = k_cos[bin * j & 15], s = k_cos[(bin * j + 12) & 15];
        if (j) { tw2[2 * j - 2] = c; tw2[2 * j - 1] = s; }
        if (!(bin & 3)) { off_re -= 2048 * (c + s); off_im -= 2048 * (c - s); }
    }
    if (!bin) { off_re -= k_dc_re; off_im -= k_dc_im; }
}
template <unsigned r> static void RAM_CODE lora_chips2_r(const uint32_t *ring, uint32_t first_q16, unsigned m, unsigned end, int32_t conj, chip_t *out) {
    uint32_t tmp[16], q = first_q16 + m * LORA_STEP_Q16 + 32768;
    const int32_t c1 = tw2[0], s1 = tw2[1], c2 = tw2[2], s2 = tw2[3], c3 = tw2[4], s3 = tw2[5], ore = off_re, oim = off_im;
    chip_t *o = out + m, *const stop = out + end;
    for (; o < stop; o++, q += LORA_STEP_Q16) {
        const uint32_t at = q >> 16 & (LORA_RING - 1);
        const uint32_t *w = ring + at;
        if (__builtin_expect(at > LORA_RING - 16, 0)) {
            for (unsigned i = 0; i < 16; i++) tmp[i] = ring[(at + i) & (LORA_RING - 1)];
            w = tmp;
        }
        int32_t x, y, re, im;
        k_fold2(w, r, &x, &y);     re = x * 127 + ore; im = y * 127 + oim;
        k_fold2(w + 1, r, &x, &y); re += x * c1 + y * s1; im += y * c1 - x * s1;
        k_fold2(w + 2, r, &x, &y); re += x * c2 + y * s2; im += y * c2 - x * s2;
        k_fold2(w + 3, r, &x, &y); re += x * c3 + y * s3; im += y * c3 - x * s3;
        re >>= 7; im >>= 7;
        const int32_t c = rot2[at & 15].c, s = rot2[at & 15].s;
        o->re = (re * c + im * s) >> 7;
        o->im = ((im * c - re * s) >> 7) * conj;
    }
}
static void RAM_CODE lora_chips2(const uint32_t *ring, uint32_t q, unsigned m, unsigned end, unsigned bin, int32_t conj, chip_t *out) {
    switch (bin & 3) {
    case 0: lora_chips2_r<0>(ring, q, m, end, conj, out); break;
    case 1: lora_chips2_r<1>(ring, q, m, end, conj, out); break;
    case 2: lora_chips2_r<2>(ring, q, m, end, conj, out); break;
    default: lora_chips2_r<3>(ring, q, m, end, conj, out); break;
    }
}
