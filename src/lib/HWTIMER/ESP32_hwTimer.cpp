#if defined(PLATFORM_ESP32)
#include "hwTimer.h"
#include "logging.h"

void (*hwTimer::callbackTick)() = nullptr;
void (*hwTimer::callbackTock)() = nullptr;

volatile bool hwTimer::running = false;
volatile bool hwTimer::isTick = false;

volatile uint32_t hwTimer::HWtimerInterval = TimerIntervalUSDefault;
volatile int32_t hwTimer::PhaseShift = 0;
volatile int32_t hwTimer::FreqOffset = 0;

// Internal implementation specific variables
static hw_timer_t *timer = NULL;
static portMUX_TYPE isrMutex = portMUX_INITIALIZER_UNLOCKED;
#if defined(TARGET_TX)
static StaticSemaphore_t timerControlStorage;
static SemaphoreHandle_t timerControlMutex = nullptr;
#endif

#if defined(TARGET_RX)
#define HWTIMER_TICKS_PER_US 5
#else
#define HWTIMER_TICKS_PER_US 1
#endif

void ICACHE_RAM_ATTR hwTimer::init(void (*callbackTick)(), void (*callbackTock)())
{

    if (!timer)
    {
#if defined(TARGET_TX)
        timerControlMutex = xSemaphoreCreateRecursiveMutexStatic(&timerControlStorage);
#endif
        hwTimer::callbackTick = callbackTick;
        hwTimer::callbackTock = callbackTock;
        timer = timerBegin(0, (APB_CLK_FREQ / 1000000 / HWTIMER_TICKS_PER_US), true);
        timerAttachInterrupt(timer, hwTimer::callback, true);
        DBGLN("hwTimer Init");
    }
}

void ICACHE_RAM_ATTR hwTimer::stop()
{
#if defined(TARGET_TX)
    lockForConfigChange();
#endif
    if (timer && running)
    {
        running = false;
        timerAlarmDisable(timer);
        DBGLN("hwTimer stop");
    }
#if defined(TARGET_TX)
    unlockForConfigChange();
#endif
}

void ICACHE_RAM_ATTR hwTimer::resume()
{
#if defined(TARGET_TX)
    lockForConfigChange();
#endif
    if (timer && !running)
    {
        // The timer must be restarted so that the new timerAlarmWrite() period is set.
        timerRestart(timer);
#if defined(TARGET_TX)
        timerAlarmWrite(timer, HWtimerInterval, true);
#else
        // We want the timer to fire tock() ASAP after enabling
        // tock() should always be the first event to maintain consistency
        isTick = false;
        // When using EDGE triggered timer, enabling the timer causes an edge so the interrupt
        // is fired immediately
        // Unlike the 8266 timer, the ESP32 timer can be started without delay.
        // It does not interrupt the currently running IsrCallback(), but triggers immediately once it has completed.
        timerAlarmWrite(timer, 0 * HWTIMER_TICKS_PER_US, true);
#endif
        running = true;
        timerAlarmEnable(timer);
        DBGLN("hwTimer resume");
    }
#if defined(TARGET_TX)
    unlockForConfigChange();
#endif
}

#if defined(TARGET_TX)
void hwTimer::lockForConfigChange()
{
    if (timerControlMutex)
        xSemaphoreTakeRecursive(timerControlMutex, portMAX_DELAY);
}

void hwTimer::unlockForConfigChange()
{
    if (timerControlMutex)
        xSemaphoreGiveRecursive(timerControlMutex);
}

void ICACHE_RAM_ATTR hwTimer::pauseForConfigChange()
{
    if (timer && running)
    {
        running = false;
        timerAlarmDisable(timer);
    }
}
#endif

void ICACHE_RAM_ATTR hwTimer::updateInterval(uint32_t time)
{
    // timer should not be running when updateInterval() is called
    HWtimerInterval = time * HWTIMER_TICKS_PER_US;
    if (timer)
    {
        DBGLN("hwTimer interval: %d", time);
        timerAlarmWrite(timer, HWtimerInterval, true);
    }
}

void ICACHE_RAM_ATTR hwTimer::phaseShift(int32_t newPhaseShift)
{
    int32_t minTicks = -(HWtimerInterval >> 2);
    int32_t maxTicks = (HWtimerInterval >> 2);

    // Convert microseconds to ticks first, then clamp to the valid tick range
    int32_t newPhaseShiftTicks = newPhaseShift * HWTIMER_TICKS_PER_US;
    PhaseShift = constrain(newPhaseShiftTicks, minTicks, maxTicks);
}

void ICACHE_RAM_ATTR hwTimer::callback(void)
{
    if (running)
    {
        portENTER_CRITICAL_ISR(&isrMutex);
#if defined(TARGET_TX)
        callbackTock();
#else
        uint32_t NextInterval = (HWtimerInterval >> 1) + FreqOffset;
        if (hwTimer::isTick)
        {
            timerAlarmWrite(timer, NextInterval, true);
            hwTimer::callbackTick();
        }
        else
        {
            NextInterval += PhaseShift;
            timerAlarmWrite(timer, NextInterval, true);
            PhaseShift = 0;
            hwTimer::callbackTock();
        }
        hwTimer::isTick = !hwTimer::isTick;
#endif
        portEXIT_CRITICAL_ISR(&isrMutex);
    }
}

#endif
