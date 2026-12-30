/* A timer of the CPU itself: goes off when the cycle counter gets to a value */
#pragma once
#include <esp_intr_alloc.h>
#include <xtensa/hal.h>

static void stream_isr(void *);
static intr_handle_t timer;

static inline uint32_t cycles() { return xthal_get_ccount(); }
static inline void timer_set(uint32_t due) { xthal_set_ccompare(1, due); }      /* also clears the interrupt */
static void timer_begin() {
    esp_intr_alloc(ETS_INTERNAL_TIMER1_INTR_SOURCE, ESP_INTR_FLAG_LEVEL3 | ESP_INTR_FLAG_IRAM, stream_isr, NULL, &timer);
}
static void timer_end() { esp_intr_free(timer); }

/* Units a recording is made of. One more than it takes: the last is read sooner */
static inline unsigned units_for(unsigned samples) {
    return samples > 2 * UNIT_MAX ? (samples + UNIT_MAX - 1) / UNIT_MAX + 1 : 2;
}
