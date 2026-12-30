#pragma once

#include <atomic>
#include "common.h"
#include "crsf_protocol.h"

typedef void (*RcChannelsOverrideCallback_fn)(uint32_t channels[], size_t channelCnt);

/**
 * @brief Abstract class that is extended to provide an interface to a handset.
 *
 * There are three implementations of the Handset class
 *
 * - CRSFHandset - implements the CRSF protocol for communicating with the handset
 * - PPMHandset - PPM protocol, can be connected to the DSC/trainer port for simple non-CRSF handsets
 * - AutoDetect - this implementation uses an RMT channel to auto-detect a PPM or CRSF handset and swap the
 *   global `handset` variable to point to instance of the actual implementation. This allows a TX module
 *   to be moved between a CRSF capable handset and PPM only handset e.g. an EdgeTX radio and a surface radio.
 */
class Handset
{
public:
    /**
     * @brief Start the handset protocol
     */
    virtual void Begin() = 0;

    /**
     * @brief End the handset protocol
     */
    virtual void End() = 0;

    /**
     * @brief  Register callback used to allow overriding of channels when received before any actions are taken with them
     *         and before RCDataCallback
     */
    void setRcChannelsOverrideCallback(RcChannelsOverrideCallback_fn callback) { RcChannelsOverrideCallback = callback; }

    /**
     * @brief register a function to be called when the protocol has read an RC data packet from the handset
     * @param callback
     */
    void setRCDataCallback(void (*callback)()) { RCdataCallback = callback; }

    /**
     * Register callback functions for state information about the connection or handset
     * @param connectedCallback called when the protocol detects a stable connection to the handset
     * @param disconnectedCallback called when the protocol loses its connection to the handset
     */
    void registerCallbacks(void (*connectedCallback)(), void (*disconnectedCallback)())
    {
        connected = connectedCallback;
        disconnected = disconnectedCallback;
    }

    /**
     * @brief Process any pending input data from the handset
     */
    virtual void handleInput() = 0;

    /**
     * Called to set the expected packet interval from the handset.
     * This can be used to synchronise the packets from the handset.
     * @param PacketInterval in microseconds
     */
    virtual void setPacketInterval(int32_t PacketInterval) { RequestedRCpacketInterval = PacketInterval; }

    /**
     * @return the maximum number of bytes that the protocol can send to the handset in a single message
     */
    virtual uint8_t GetMaxPacketBytes() const { return 255; }

    /**
     * Depending on the baud-rate selected and the module type (full/half duplex) will determine the minimum
     * supported packet interval.
     * @return the minimum interval between packets supported by the current configuration.
     */
    virtual int getMinPacketInterval() const { return 1; }

    /**
     * @brief Called to indicate to the protocol that a packet has just been sent over-the-air
     * This is used to synchronise the packets from the handset to the OTA protocol to minimise latency
     */
    virtual void JustSentRFpacket() {}

    /**
     * @brief Run any RcChannelsOverride callback
     *        Should be called by incoming ChannelData generators before RCDataReceived()
     */
    void PerformChannelOverrides(uint32_t channels[], size_t channelCount)
    {
        // HT Enable can be on an AUX that the override itself replaces. Sample
        // the handset here, without ever publishing a raw frame to the RF task.
        #if defined(PLATFORM_ESP32) || defined(UNIT_TEST)
        static_assert(CRSF_NUM_CHANNELS <= 16, "Two bits per channel must fit in one word");
        uint32_t switches = 0;
        for (unsigned ch = AUX1; ch < channelCount && ch < CRSF_NUM_CHANNELS; ++ch)
        {
            switches |= (CRSF_to_BIT(channels[ch]) ? AUX_HIGH : AUX_LOW) << (2 * ch);
        }
        // A short PPM frame leaves the remaining channels alone, like RCDataReceived.
        if (channelCount < CRSF_NUM_CHANNELS)
        {
            switches |= rawAuxSwitches().load(std::memory_order_relaxed) & (~0U << (2 * channelCount));
        }
        rawAuxSwitches().store(switches, std::memory_order_relaxed);
        #endif

        if (RcChannelsOverrideCallback)
            RcChannelsOverrideCallback(channels, channelCount);
    }

    static bool isRawAuxActive(unsigned ch, bool inverted)
    {
        if (ch < AUX1 || ch >= CRSF_NUM_CHANNELS)
            return false;
        const uint32_t mask = (inverted ? AUX_LOW : AUX_HIGH) << (2 * ch);
        return (rawAuxSwitches().load(std::memory_order_relaxed) & mask) != 0;
    }

    static void clearRawAuxSwitches() { rawAuxSwitches().store(0, std::memory_order_relaxed); }

    /**
     * Inform the handset that a valid RC packet has been received
     */
    void RCDataReceived(uint32_t channels[], size_t channelCount)
    {
        RCdataLastRecv = micros();
        for (unsigned ch=0; ch<channelCount; ++ch)
            ChannelData[ch] = channels[ch];
        if (RCdataCallback)
            RCdataCallback();
    }

    /**
     * @return the time in microseconds when the last RC packet was received from the handset
     */
    uint32_t GetRCdataLastRecv() const { return RCdataLastRecv; }

#if defined(DEBUG_TX_FREERUN)
    /**
     * @brief Can be used to force a connected callback for debugging
     */
    void forceConnection() { if (connected) connected(); }
#endif

protected:
    virtual ~Handset() = default;

    bool controllerConnected = false;
    RcChannelsOverrideCallback_fn RcChannelsOverrideCallback = nullptr;
    void (*RCdataCallback)() = nullptr;  // called when there is new RC data
    void (*disconnected)() = nullptr;    // called when RC packet stream is lost
    void (*connected)() = nullptr;       // called when RC packet stream is regained

    int32_t RequestedRCpacketInterval = 5000; // default to 200hz as per 'normal'

private:
    // Neither polarity is active until the handset supplies the channel.
    static constexpr uint32_t AUX_HIGH = 1;
    static constexpr uint32_t AUX_LOW = 2;
    static std::atomic<uint32_t> &rawAuxSwitches()
    {
        // Backpack can poll on the other core while AutoDetect replaces the handset.
        static std::atomic<uint32_t> switches{0};
        return switches;
    }

    volatile uint32_t RCdataLastRecv = 0;
};

#ifdef TARGET_TX
extern Handset *handset;
#endif
