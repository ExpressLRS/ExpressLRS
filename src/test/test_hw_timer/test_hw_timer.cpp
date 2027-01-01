#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <unity.h>

#define TARGET_TX
#include "targets.h"
#define PLATFORM_ESP32

struct hw_timer_t
{
    void (*callback)();
};

struct StaticSemaphore_t
{
    std::recursive_mutex mutex;
};

using SemaphoreHandle_t = StaticSemaphore_t *;
using portMUX_TYPE = int;

#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL_ISR(mutex) (void)(mutex)
#define portEXIT_CRITICAL_ISR(mutex) (void)(mutex)
#define portMAX_DELAY 0
#define APB_CLK_FREQ 80000000

static hw_timer_t fakeTimer;
static std::atomic<unsigned> lockAttempts;

static SemaphoreHandle_t xSemaphoreCreateRecursiveMutexStatic(StaticSemaphore_t *storage)
{
    return storage;
}

static void xSemaphoreTakeRecursive(SemaphoreHandle_t mutex, int)
{
    ++lockAttempts;
    mutex->mutex.lock();
}

static void xSemaphoreGiveRecursive(SemaphoreHandle_t mutex)
{
    mutex->mutex.unlock();
}

static hw_timer_t *timerBegin(int, int, bool) { return &fakeTimer; }
static void timerAttachInterrupt(hw_timer_t *timer, void (*callback)(), bool) { timer->callback = callback; }
static void timerAlarmDisable(hw_timer_t *) {}
static void timerAlarmEnable(hw_timer_t *) {}
static void timerAlarmWrite(hw_timer_t *, uint64_t, bool) {}
static void timerRestart(hw_timer_t *) {}

#include "../../lib/HWTIMER/ESP32_hwTimer.cpp"

static unsigned ticks;
static void tick() { ++ticks; }

void setUp()
{
    hwTimer::stop();
    ticks = 0;
}

void tearDown() {}

static bool waitForAttempt(unsigned previous)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (lockAttempts.load() == previous && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    return lockAttempts.load() != previous;
}

void test_pause_suppresses_callbacks_until_resume()
{
    hwTimer::resume();
    fakeTimer.callback();
    hwTimer::lockForConfigChange();
    hwTimer::pauseForConfigChange();
    fakeTimer.callback();
    const unsigned pausedTicks = ticks;
    hwTimer::resume();
    hwTimer::unlockForConfigChange();
    fakeTimer.callback();

    TEST_ASSERT_EQUAL_UINT(1, pausedTicks);
    TEST_ASSERT_EQUAL_UINT(2, ticks);
}

void test_stop_during_commit_wins_over_commit_resume()
{
    hwTimer::resume();
    hwTimer::lockForConfigChange();
    hwTimer::pauseForConfigChange();
    std::atomic<bool> completed(false);
    const unsigned previous = lockAttempts.load();
    std::thread other([&] {
        hwTimer::stop();
        completed = true;
    });
    const bool attempted = waitForAttempt(previous);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const bool stoppedBeforeRelease = completed.load();
    hwTimer::resume();
    hwTimer::unlockForConfigChange();
    other.join();

    TEST_ASSERT_TRUE(attempted);
    TEST_ASSERT_FALSE(stoppedBeforeRelease);
    TEST_ASSERT_TRUE(completed.load());
    TEST_ASSERT_FALSE(hwTimer::running);
}

void test_binding_stop_reset_and_resume_wait_for_commit()
{
    hwTimer::resume();
    hwTimer::lockForConfigChange();
    hwTimer::pauseForConfigChange();
    std::atomic<unsigned> nonce(42);
    const unsigned previous = lockAttempts.load();
    std::thread binding([&] {
        hwTimer::stop();
        nonce = 0;
        hwTimer::resume();
    });
    const bool attempted = waitForAttempt(previous);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const unsigned nonceDuringCommit = nonce.load();
    nonce += 5;
    hwTimer::resume();
    hwTimer::unlockForConfigChange();
    binding.join();

    TEST_ASSERT_TRUE(attempted);
    TEST_ASSERT_EQUAL_UINT(42, nonceDuringCommit);
    TEST_ASSERT_EQUAL_UINT(0, nonce.load());
    TEST_ASSERT_TRUE(hwTimer::running);
}

void test_resume_waits_when_timer_was_already_stopped()
{
    hwTimer::lockForConfigChange();
    std::atomic<bool> completed(false);
    const unsigned previous = lockAttempts.load();
    std::thread other([&] {
        hwTimer::resume();
        completed = true;
    });
    const bool attempted = waitForAttempt(previous);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const bool resumedBeforeRelease = completed.load();
    hwTimer::unlockForConfigChange();
    other.join();

    TEST_ASSERT_TRUE(attempted);
    TEST_ASSERT_FALSE(resumedBeforeRelease);
    TEST_ASSERT_TRUE(hwTimer::running);
}

int main()
{
    hwTimer::init(nullptr, tick);
    UNITY_BEGIN();
    RUN_TEST(test_pause_suppresses_callbacks_until_resume);
    RUN_TEST(test_stop_during_commit_wins_over_commit_resume);
    RUN_TEST(test_binding_stop_reset_and_resume_wait_for_commit);
    RUN_TEST(test_resume_waits_when_timer_was_already_stopped);
    return UNITY_END();
}
