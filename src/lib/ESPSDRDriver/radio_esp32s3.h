/* Radio and capture registers of the ESP32-S3. From ESPARGOS esp-sdr (GPL-3.0-or-later). Same interface as radio_esp32.h */
#pragma once
#include <esp_heap_caps_init.h>
#include <esp_rom_sys.h>
#include <heap_memory_layout.h>
#include <soc/soc.h>

#define CYC_US     240u
#define RING       8192u
#define UNIT_MAX   8000u        /* recorded before the banks swap; the rest is margin for a late swap */
#include "timer_xtensa.h"
#define BANK(b)    ((uint32_t *)(0x3fcc0000 + (b) * 0x10000))
#define GAIN_MAX   72u
#define SRAM_OWNER 0x600c101cu
#define DUMP_CTRL  0x60033d5cu
#define DUMP_INDEX 0x60033d60u
SOC_RESERVE_MEMORY_REGION(0x3fcc0000, 0x3fce0000, iq_dump);     /* static data must end below */

extern "C" {
void rom_pbus_workmode(void);
void rom_pbus_xpd_rx_on(int);
void rom_pbus_xpd_tx_off(void);
void rom_set_rxclk_en(int);
void set_chanfreq(unsigned, unsigned);
void set_rf_freq_offset(unsigned, unsigned, int);
void stop_tx_tone(unsigned);
void phy_force_rx_gain(unsigned, unsigned);
unsigned rom_chip_i2c_readReg(unsigned, unsigned, unsigned);
void rom_chip_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);
void txcal_debuge_mode(void);
void txcal_work_mode(void);
}

static const uint8_t filters[] = {4, 5, 12, 13};      /* receiver, transmitter */
static uint32_t owner_idle, saved[4];

/* A new gain is only taken over when forcing it begins */
static void radio_gain(unsigned g) {
    phy_force_rx_gain(0, g);
    esp_rom_delay_us(2);
    phy_force_rx_gain(1, g);
}

static void radio_setup(unsigned mhz, unsigned khz) {
    set_chanfreq(2412, 0);
    set_rf_freq_offset(0, mhz, khz);
    stop_tx_tone(1);
    rom_pbus_workmode();
    rom_pbus_xpd_tx_off();
    rom_pbus_xpd_rx_on(1);
    rom_set_rxclk_en(1);
    for (unsigned i = 0; i < 4; i++) {      /* widest analog filters: the far channels must alias in */
        saved[i] = rom_chip_i2c_readReg(0x67, 0, filters[i]);
        rom_chip_i2c_writeReg(0x67, 0, filters[i], saved[i] & ~63u);
    }
}

static void radio_restore() {
    phy_force_rx_gain(0, 0);
    for (unsigned i = 0; i < 4; i++) rom_chip_i2c_writeReg(0x67, 0, filters[i], saved[i]);
}

/* The calibration tone generator: a frequency offset from the LO in steps of 160MHz / 4096. Its phase goes on
 * smoothly when the step changes. The registers come from disassembling libphy */
#define TONE_CTRL  0x60006040u
#define TONE_FINE  0x60006050u
#define TONE_HZ    39062.5f
#define TONE_ATTEN 40u

static inline __attribute__((always_inline)) void tone(int step) {
    REG_WRITE(TONE_FINE, step & 3);
    REG_WRITE(TONE_CTRL, BIT(29) | BIT(18) | (-TONE_ATTEN & 255) << 10 | (step >> 2 & 1023));
}
static inline __attribute__((always_inline)) void tone_off() { REG_WRITE(TONE_CTRL, BIT(29)); }

static void radio_tx(bool on) {
    if (on) {
        tone_off();
        txcal_debuge_mode();                /* receiver off, transmitter on */
        REG_CLR_BIT(0x60006000, BIT(26));   /* transmit the tone */
        REG_SET_BIT(0x600061e4, BIT(10));
    } else {
        txcal_work_mode();
        rom_pbus_xpd_tx_off();
        rom_pbus_xpd_rx_on(1);
        rom_set_rxclk_en(1);
    }
}

static inline __attribute__((always_inline)) void dump_owner(uint32_t v) {
    REG_WRITE(SRAM_OWNER, v);
    asm volatile("memw");
}

static inline __attribute__((always_inline)) void dump_bank(unsigned b) { dump_owner(owner_idle | 2u << b); }

static void capture_init() {
    owner_idle = REG_READ(SRAM_OWNER) & ~15u;
    REG_WRITE(DUMP_CTRL, 0);
    REG_WRITE(0x60033d90, 0x000c2040);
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
