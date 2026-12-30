#include <unity.h>
#include <stdint.h>

#include "../../lib/LBT/LbtPendingTx.h"

#define Regulatory_Domain_EU_CE_2400
#define ICACHE_RAM_ATTR
#define DYNPOWER_UPDATE_MISSED 0

static LbtPendingTx lbtPendingTx;
static uint32_t nowUs;
static uint8_t OtaNonce;
static bool commitInProgress;
static bool InBindingMode;
static bool blockNextSend;
static bool expectTelemetry;
static unsigned completionCount;
static unsigned sendCount;
static uint8_t completedNonce;
static uint8_t sentNonce;

enum { connected, awaitingModelId } connectionState;
enum { ttrpTransmitting, ttrpPreReceiveGap, ttrpExpectingTelem } TelemetryRcvPhase;

struct FakeRadio
{
    void TXdoneCallback()
    {
        ++completionCount;
        completedNonce = OtaNonce;
        if (expectTelemetry)
            TelemetryRcvPhase = ttrpPreReceiveGap;
    }
} Radio;

struct FakeHandset
{
    void JustSentRFpacket() {}
} fakeHandset, *handset = &fakeHandset;

struct FakeRate { uint8_t numOfSends; } rate, *ExpressLRS_currAirRate_Modparams = &rate;
struct FakeLinkStats { uint8_t downlink_Link_quality; } linkStats;
struct FakeLq
{
    uint8_t getLQ() { return 100; }
    void inc() {}
    bool currentIsSet() { return false; }
} LqTQly, LBTSuccessCalc;

static uint32_t micros() { return nowUs; }
static void nonceAdvance() { ++OtaNonce; }
static void switchDiversityAntennas() {}
static void DynamicPower_TelemetryUpdate(int) {}
static void SendRCdataToRF()
{
    ++sendCount;
    sentNonce = OtaNonce;
    if (blockNextSend)
        lbtPendingTx.start(nowUs, 500);
}

#include "../../src/tx_timer.inc"

void setUp()
{
    lbtPendingTx = LbtPendingTx();
    nowUs = 1000;
    OtaNonce = 7;
    commitInProgress = false;
    InBindingMode = false;
    blockNextSend = false;
    expectTelemetry = false;
    completionCount = 0;
    sendCount = 0;
    completedNonce = 0;
    sentNonce = 0;
    rate.numOfSends = 1;
    connectionState = connected;
    TelemetryRcvPhase = ttrpTransmitting;
}

void tearDown() {}

static void delayedCompletionRunsBeforeNonceAndTelemetryAdvance()
{
    lbtPendingTx.start(nowUs, 500);
    expectTelemetry = true;
    nowUs = 1100;

    timerCallback();

    TEST_ASSERT_EQUAL_UINT(1, completionCount);
    TEST_ASSERT_EQUAL_UINT8(7, completedNonce);
    TEST_ASSERT_EQUAL_UINT8(8, OtaNonce);
    TEST_ASSERT_EQUAL(ttrpExpectingTelem, TelemetryRcvPhase);
    TEST_ASSERT_EQUAL_UINT(0, sendCount);
    LbtSkippedTxDone(true);
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
}

static void delayedCompletionCannotConsumeLaterTransmissions()
{
    lbtPendingTx.start(nowUs, 500);
    nowUs = 2000;
    blockNextSend = true;

    timerCallback();
    TEST_ASSERT_EQUAL_UINT8(7, completedNonce);
    TEST_ASSERT_EQUAL_UINT8(8, sentNonce);
    TEST_ASSERT_EQUAL_UINT(1, completionCount);

    nowUs = 2499;
    LbtSkippedTxDone();
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
    nowUs = 2500;
    LbtSkippedTxDone();
    TEST_ASSERT_EQUAL_UINT(2, completionCount);
    TEST_ASSERT_EQUAL_UINT8(8, completedNonce);

    blockNextSend = false;
    nowUs = 3000;
    timerCallback();
    TEST_ASSERT_EQUAL_UINT8(9, sentNonce);
    LbtSkippedTxDone(true);
    TEST_ASSERT_EQUAL_UINT(2, completionCount);
}

static void completionWrapsMicrosAndIsNotRepeatedByTimer()
{
    lbtPendingTx.start(UINT32_MAX - 99, 200);
    nowUs = 99;
    LbtSkippedTxDone();
    TEST_ASSERT_EQUAL_UINT(0, completionCount);
    nowUs = 100;
    LbtSkippedTxDone();
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
    timerCallback();
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
}

static void completionPrecedesCommitNonceAdvance()
{
    lbtPendingTx.start(nowUs, 500);
    commitInProgress = true;
    timerCallback();
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
    TEST_ASSERT_EQUAL_UINT8(7, completedNonce);
    TEST_ASSERT_EQUAL_UINT8(8, OtaNonce);
    TEST_ASSERT_EQUAL_UINT(0, sendCount);
}

static void forcedCompletionDoesNotRepeatOnNextTick()
{
    lbtPendingTx.start(nowUs, 500);
    LbtSkippedTxDone(true);
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
    TEST_ASSERT_EQUAL_UINT8(7, completedNonce);
    timerCallback();
    TEST_ASSERT_EQUAL_UINT(1, completionCount);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(delayedCompletionRunsBeforeNonceAndTelemetryAdvance);
    RUN_TEST(delayedCompletionCannotConsumeLaterTransmissions);
    RUN_TEST(completionWrapsMicrosAndIsNotRepeatedByTimer);
    RUN_TEST(completionPrecedesCommitNonceAdvance);
    RUN_TEST(forcedCompletionDoesNotRepeatOnNextTick);
    return UNITY_END();
}
