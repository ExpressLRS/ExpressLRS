#pragma once

#include "targets.h"
#include "SX12xxDriverCommon.h"
#include "SX1280_Regs.h"

#define RADIO_SNR_SCALE 4 // Units for LastPacketSNRRaw

/**
 * Radio made of nothing but an ESP32: its Wi-Fi radio records raw I/Q and core 0 decodes it. To reply, core 0 plays
 * chirps on the radio's calibration tone generator.
 * Has the interface of SX1280Driver, and takes the same modulation constants.
 *
 * Decoding ends long after the packet. The TOCK, which moves on to the next nonce, has to wait for that:
 * it is due TockDelay us after LastPacketEnd (micros()). The TICK, half a period earlier, must not wait for it.
 */
class ESPSDRDriver : public SX12xxDriverCommon
{
public:
    volatile uint32_t TockDelay = 1700;
    volatile uint32_t LastPacketEnd;
    volatile uint32_t ReplyDelay = 900;         // us from the end of a packet to the reply
    volatile uint32_t ReplyFreq;                // of the next packet, 0 without a link

    bool Begin();
    void End();
    void SetTxIdleMode();
    void Config(uint8_t bw, uint8_t sf, uint8_t cr, uint32_t freq,
                uint8_t PreambleLength, bool InvertIQ, uint8_t PayloadLength,
                uint32_t flrcSyncWord, uint16_t flrcCrcSeed, RadioBandMod::Combined modulation);
    void RXnb();

    // All channels are received at once, and the decoder sees which one a packet came in on
    void SetFrequencyReg(uint32_t freq, SX12XX_Radio_Number_t radioNumber, bool doRx = false) { currFreq = freq; }

    // Sends after the next packet on ReplyFreq, then receives again by itself. Does not call TXdoneCallback
    void TXnb(uint8_t *data, bool sendGeminiBuffer, uint8_t *dataGemini, SX12XX_Radio_Number_t radioNumber);
#if defined(PLATFORM_ESP32_C3)
    static constexpr unsigned REPLY_AHEAD = 2;  // Replies have to be prepared this many packets ahead
    void HandOver();                            // Calls RXdoneCallback with the packet that is due at this TOCK
#else
    static constexpr unsigned REPLY_AHEAD = 1;
    void HandOver() {}
#endif
    void SetOutputPower(int8_t power) {}
    void startCWTest(uint32_t freq, SX12XX_Radio_Number_t radioNumber) {}

    // The decoder follows the transmitter's frequency by itself
    bool GetFrequencyErrorbool(SX12XX_Radio_Number_t radioNumber) { return false; }
    bool FrequencyErrorAvailable() const { return false; }

    int8_t GetRssiInst(SX12XX_Radio_Number_t radioNumber) { return LastPacketRSSI; }
    void GetLastPacketStats() {}
    void CheckForSecondPacket() {}
};
