/* Radio and capture registers of the original ESP32. From ESPARGOS esp-sdr (GPL-3.0-or-later), except for the ring
 * with two 32K banks swapped by MAC_DUMP_MODE */
#pragma once
#include <esp_heap_caps_init.h>
#include <heap_memory_layout.h>
#include <soc/soc.h>
#include <soc/dport_reg.h>
#include <soc/dport_access.h>

#define CYC_US     240u
#define RING       8192u
#define UNIT_MAX   8000u        /* recorded before the banks swap; the rest is margin for a late swap */
#include "timer_xtensa.h"
#define BANK(b)    ((uint32_t *)((b) ? 0x3fff0000 : 0x3ffe8000))
#define GAIN_MAX   72u
#define DUMP_CTRL  0x60033d90u
#define DUMP_INDEX 0x60033d94u
#define RX_GAIN    0x3ff5c02cu
#define ADC_CTRL   0x3ff460a0u
SOC_RESERVE_MEMORY_REGION(0x3ffe8000, 0x3fff8000, iq_dump);

extern "C" {
void rom_pbus_workmode(void);
void rom_pbus_xpd_rx_on(int);
void rom_pbus_xpd_tx_off(void);
void rom_set_rxclk_en(int);
void set_chanfreq(unsigned, unsigned);
void rom_set_rf_freq_offset(unsigned, unsigned, int);
unsigned ram_chip_i2c_readReg(unsigned, unsigned, unsigned);
void ram_chip_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);
unsigned rom_chip_i2c_readReg(unsigned, unsigned, unsigned);
void rom_chip_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);
}

static uint32_t owner_idle, saved[7];

static void radio_gain(unsigned g) { REG_WRITE(RX_GAIN, (REG_READ(RX_GAIN) & 0x7fffff) | g << 24 | BIT(23)); }

static void radio_setup(unsigned mhz, unsigned khz) {
    set_chanfreq(2412, 0);
    saved[0] = REG_READ(RX_GAIN);
    saved[1] = ram_chip_i2c_readReg(0x62, 1, 0);
    saved[2] = rom_chip_i2c_readReg(0x67, 1, 1);
    saved[3] = rom_chip_i2c_readReg(0x67, 1, 2);
    saved[4] = DPORT_REG_READ(ADC_CTRL);
    saved[5] = rom_chip_i2c_readReg(0x67, 1, 3);
    saved[6] = rom_chip_i2c_readReg(0x67, 1, 4);
    ram_chip_i2c_writeReg(0x62, 1, 0, ram_chip_i2c_readReg(0x62, 1, 0) & ~0x80u);  /* let the PLL retune */
    rom_set_rf_freq_offset(0, mhz, (khz * 1024 + 500) / 1000);                     /* 40 MHz crystal */
    rom_pbus_workmode();
    rom_pbus_xpd_tx_off();
    rom_pbus_xpd_rx_on(1);
    rom_set_rxclk_en(1);
    for (unsigned r = 1; r < 5; r++)        /* widest analog filters: receiver (the far channels must alias in), transmitter */
        rom_chip_i2c_writeReg(0x67, 1, r, rom_chip_i2c_readReg(0x67, 1, r) & ~127u);
    DPORT_REG_WRITE(ADC_CTRL, DPORT_REG_READ(ADC_CTRL) | BIT(9) | BIT(8));         /* keep the ADC on */
}

static void radio_restore() {
    REG_WRITE(RX_GAIN, saved[0]);
    ram_chip_i2c_writeReg(0x62, 1, 0, saved[1]);
    rom_chip_i2c_writeReg(0x67, 1, 1, saved[2]);
    rom_chip_i2c_writeReg(0x67, 1, 2, saved[3]);
    rom_chip_i2c_writeReg(0x67, 1, 3, saved[5]);
    rom_chip_i2c_writeReg(0x67, 1, 4, saved[6]);
    DPORT_REG_WRITE(ADC_CTRL, saved[4]);
}

/* The calibration tone generator: a frequency offset from the LO in steps of 160MHz / 4096. Its phase goes on
 * smoothly when the step changes. Heard by another radio, the edges of the band are ~10dB below the middle.
 * The idea comes from github.com/villimikko/esp32-s3-elrs-receiver, the registers from disassembling ROM and libphy */
#define TONE_CTRL  0x600060b8u
#define TONE_FINE  0x600050a8u
#define TONE_HZ    39062.5f
#define TONE_ATTEN 40u          /* quarter dB below full scale. Absolute power was never measured */

extern "C" {
void rom_pbus_debugmode(void);
void rom_pbus_xpd_rx_off(void);
void ram_pbus_xpd_tx_on(unsigned, unsigned);
unsigned ram_txbbgain_to_index(unsigned);
void rom_pbus_set_dco(const void *);
void rom_set_txclk_en(int);
extern uint16_t tx_rf_ana_gain[2];
extern uint8_t chip7_sleep_params[];
}

static inline __attribute__((always_inline)) void tone(int step) {
    REG_WRITE(TONE_FINE, step & 3);
    REG_WRITE(TONE_CTRL, BIT(29) | BIT(18) | (-TONE_ATTEN & 255) << 10 | (step >> 2 & 1023));
}
static inline __attribute__((always_inline)) void tone_off() { REG_WRITE(TONE_CTRL, BIT(29)); }

static void radio_tx(bool on) {
    rom_pbus_debugmode();
    if (on) {
        tone_off();
        rom_pbus_xpd_rx_off();
        ram_pbus_xpd_tx_on(tx_rf_ana_gain[0], tx_rf_ana_gain[1]);
        rom_pbus_set_dco(chip7_sleep_params + 12 + 8 * ram_txbbgain_to_index(tx_rf_ana_gain[1]));   /* less LO leakage */
        rom_set_txclk_en(1);
    } else {
        tone_off();
        rom_set_txclk_en(0);
        rom_pbus_xpd_tx_off();
        rom_pbus_xpd_rx_on(1);      /* has no effect after pbus_workmode */
        rom_pbus_workmode();
    }
}

static inline __attribute__((always_inline)) void dump_owner(uint32_t v) {
    DPORT_REG_WRITE(DPORT_IRAM_DRAM_AHB_SEL_REG, v);
    asm volatile("memw");
}

static inline __attribute__((always_inline)) void dump_bank(unsigned b) { dump_owner(owner_idle | (b ? 1u : 2u) << DPORT_MAC_DUMP_MODE_S); }

static void capture_init() {
    owner_idle = DPORT_REG_READ(DPORT_IRAM_DRAM_AHB_SEL_REG) & ~DPORT_MAC_DUMP_MODE_M;
    REG_WRITE(DUMP_CTRL, 0);
    REG_WRITE(0x60033dc4, 0x03020100);
}

static inline __attribute__((always_inline)) void dump_run() {
    const uint32_t ctrl = BIT(16) | BIT(17) | RING;         /* 16 MS/s, ring */
    dump_bank(0);
    REG_WRITE(DUMP_CTRL, ctrl | BIT(18));
    REG_WRITE(DUMP_CTRL, ctrl);
    REG_WRITE(DUMP_CTRL, ctrl | BIT(31));
}

static inline __attribute__((always_inline)) void dump_stop() {
    REG_WRITE(DUMP_CTRL, 0);
    dump_owner(owner_idle);
}
