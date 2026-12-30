/* The ESP32-C3's CPU has no timer that compares with its cycle counter. This is its second general timer, ELRS has the first */
#pragma once
#include <esp_freertos_hooks.h>
#include <hal/cpu_hal.h>

static void stream_isr(void *);
static bool stream_idle();
static hw_timer_t *timer;
static volatile uint32_t timer_due;

static inline uint32_t cycles() { return cpu_hal_get_cycle_count(); }

static void IRAM_ATTR timer_set(uint32_t due) {
    const int32_t left = (int32_t)(due - cycles()) / (int)CYC_US - 5;       /* the rest is waited for */
    timer_due = due;
    timerAlarmWrite(timer, timerRead(timer) + (left > 2 ? left : 2), false);
    timerAlarmEnable(timer);
}

static void IRAM_ATTR timer_isr() {
    if (stream_idle()) return;
    while ((int32_t)(cycles() - timer_due) < 0);
    stream_isr(NULL);
}

/* The cycle counter stops while the CPU sleeps. With a hook that returns false the idle task does not let it */
static bool stay_awake() { return false; }

static void timer_begin() {
    esp_register_freertos_idle_hook(stay_awake);
    timer = timerBegin(1, 80, true);
    timerAttachInterrupt(timer, timer_isr, false);
}
static void timer_end() {
    timerEnd(timer);
    esp_deregister_freertos_idle_hook(stay_awake);
}

/* Units a recording is made of. Two at most: a bank cannot be read, and so not be used again, before the end */
static inline unsigned units_for(unsigned samples) { return samples > UNIT_MAX ? 2 : 1; }
