#pragma once

#include "common.h"
#if defined(TARGET_RX) && defined(HAS_SERIAL3)
#include "config.h"
#endif

#if defined(PLATFORM_ESP32)
#include "soc/soc_caps.h"
#endif

inline bool isSRXL2Selected(uint8_t port, uint8_t primaryProtocol, uint8_t secondaryProtocol, bool isAirport)
{
    if (port == 0) return !isAirport && (primaryProtocol == PROTOCOL_SRXL2 || primaryProtocol == PROTOCOL_SRXL2_AIR);
#if defined(PLATFORM_ESP32) || defined(SRXL2_ADAPTER_TEST)
    if (port == 1) return secondaryProtocol == PROTOCOL_SERIAL1_SRXL2 || secondaryProtocol == PROTOCOL_SERIAL1_SRXL2_AIR;
#endif
    return false;
}

inline bool supportsSRXL2(uint8_t port, int8_t signalPin, bool primaryEnabled)
{
#if defined(TARGET_RX) && defined(PLATFORM_ESP32) && \
    (defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32S3))
    return port <= 1 && signalPin >= 0 && signalPin < 64 &&
        ((uint64_t(SOC_GPIO_VALID_OUTPUT_GPIO_MASK) >> signalPin) & 1) &&
        (port != 0 || primaryEnabled);
#else
    return false;
#endif
}

inline bool supportsSRXL2(uint8_t port, int8_t signalPin)
{
#if defined(TARGET_RX)
    return supportsSRXL2(port, signalPin, !OPT_CRSF_RCVR_NO_SERIAL);
#else
    return false;
#endif
}

#if defined(TARGET_RX)
inline uint8_t configuredSerial3Protocol()
{
#if defined(HAS_SERIAL3)
    return config.GetSerial2Protocol();
#else
    return 0;
#endif
}

// Preview getSerialPins() against the proposed PWM mapping, one direction at a time.
template<typename ModeAt>
inline void resolvePrimarySerialPins(int8_t &rx, int8_t &tx, ModeAt modeAt)
{
    rx = GPIO_PIN_RCSIGNAL_RX;
    tx = GPIO_PIN_RCSIGNAL_TX;
    if (rx != UNDEF_PIN || tx != UNDEF_PIN || !OPT_HAS_SERVO_OUTPUT) return;
    for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
    {
        if (modeAt(ch) != somSerial) continue;
        if (GPIO_PIN_PWM_OUTPUTS[ch] == U0RXD_GPIO_NUM) rx = U0RXD_GPIO_NUM;
        if (GPIO_PIN_PWM_OUTPUTS[ch] == U0TXD_GPIO_NUM) tx = U0TXD_GPIO_NUM;
    }
#if defined(DEBUG_LOG) || defined(DEBUG_RCVR_LINKSTATS)
    if (rx != UNDEF_PIN || tx != UNDEF_PIN)
    {
        rx = U0RXD_GPIO_NUM;
        tx = U0TXD_GPIO_NUM;
    }
#endif
}

#if defined(PLATFORM_ESP32)
inline bool serial1HasRequiredPins(eSerial1Protocol protocol, int8_t rx, int8_t tx)
{
    switch (protocol)
    {
        case PROTOCOL_SERIAL1_OFF:
            return true;
        case PROTOCOL_SERIAL1_CRSF:
        case PROTOCOL_SERIAL1_INVERTED_CRSF:
            return tx != UNDEF_PIN || rx != UNDEF_PIN;
        case PROTOCOL_SERIAL1_GPS:
        case PROTOCOL_SERIAL1_SCORPION_TLM:
            return rx != UNDEF_PIN;
        default:
            return tx != UNDEF_PIN;
    }
}

template<typename ModeAt>
inline void resolveSerial1Pins(int8_t &rx, int8_t &tx, ModeAt modeAt)
{
    rx = GPIO_PIN_SERIAL1_RX;
    tx = GPIO_PIN_SERIAL1_TX;
    if (rx == UNDEF_PIN)
        for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
            if (modeAt(ch) == somSerial1RX) rx = GPIO_PIN_PWM_OUTPUTS[ch];
    if (tx == UNDEF_PIN)
        for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
            if (modeAt(ch) == somSerial1TX) tx = GPIO_PIN_PWM_OUTPUTS[ch];
}
#endif
#endif

template<typename ModeAt>
inline bool supportsSRXL2(ModeAt modeAt)
{
#if defined(TARGET_RX) && defined(PLATFORM_ESP32)
    int8_t rx, tx;
    resolvePrimarySerialPins(rx, tx, modeAt);
    return supportsSRXL2(0, tx);
#else
    return false;
#endif
}

inline bool isValidSerialProtocolPair(uint8_t primary, uint8_t secondary)
{
#if defined(PLATFORM_ESP32)
    return primary <= PROTOCOL_SRXL2_AIR && secondary <= PROTOCOL_SERIAL1_SRXL2_AIR &&
        !(isSRXL2Selected(0, primary, secondary, false) && isSRXL2Selected(1, primary, secondary, false));
#else
    return primary <= PROTOCOL_SRXL2_AIR && secondary == 0;
#endif
}

#if defined(TARGET_RX)
template<typename ModeAt>
inline bool isValidSRXL2Pin(uint8_t port, uint8_t primary, uint8_t secondary, bool isAirport, ModeAt modeAt,
                            uint8_t tertiary = configuredSerial3Protocol())
{
    int8_t rx, tx;
    resolvePrimarySerialPins(rx, tx, modeAt);
#if defined(DEBUG_CRSF_NO_OUTPUT)
    const bool primaryEnabled = false;
#else
    const bool primaryEnabled = rx != UNDEF_PIN || tx != UNDEF_PIN;
#endif
    int8_t otherRx = UNDEF_PIN, otherTx = UNDEF_PIN;
    uint8_t requiredMode = somSerial;
#if defined(PLATFORM_ESP32)
    if (port == 1)
    {
        if (primaryEnabled)
        {
            otherRx = isSRXL2Selected(0, primary, secondary, isAirport) ? UNDEF_PIN : rx;
            otherTx = tx;
        }
        resolveSerial1Pins(rx, tx, modeAt);
        requiredMode = somSerial1TX;
    }
    else if (secondary != PROTOCOL_SERIAL1_OFF && !isSRXL2Selected(1, primary, secondary, isAirport))
    {
        // Primary Smart wins at boot over a malformed stored both-Smart pair.
        resolveSerial1Pins(otherRx, otherTx, modeAt);
        if (!serial1HasRequiredPins(eSerial1Protocol(secondary), otherRx, otherTx))
            otherRx = otherTx = UNDEF_PIN; // The receiver leaves this port inactive.
        else if (secondary == PROTOCOL_SERIAL1_SBUS || secondary == PROTOCOL_SERIAL1_INVERTED_SBUS ||
            secondary == PROTOCOL_SERIAL1_DJI_RS_PRO || secondary == PROTOCOL_SERIAL1_SUMD ||
            secondary == PROTOCOL_SERIAL1_TRAMP || secondary == PROTOCOL_SERIAL1_SMARTAUDIO ||
            secondary == PROTOCOL_SERIAL1_MSP_DISPLAYPORT)
            otherRx = UNDEF_PIN; // These stock cases initialize TX only.
    }
#endif
#if defined(HAS_SERIAL3)
    if (tertiary != PROTOCOL_SERIAL1_OFF)
    {
#if defined(CONFIG_IDF_TARGET_ESP32)
        // Classic ESP32 uses UART2 for SRXL2 TX even when listening on UART0 or UART1.
        return false;
#else
        // PWM pin collisions are checked below. Dedicated Serial3 pins are independent of PWM.
        if (tx == GPIO_PIN_SERIAL2_TX || tx == GPIO_PIN_SERIAL2_RX) return false;
#endif
    }
#endif
    if (!supportsSRXL2(port, tx, primaryEnabled) || tx == otherRx || tx == otherTx) return false;
    for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
        if (GPIO_PIN_PWM_OUTPUTS[ch] == tx && modeAt(ch) != requiredMode) return false;
    return true;
}

template<typename ModeAt>
inline bool isValidSRXL2Config(uint8_t primary, uint8_t secondary, bool isAirport, ModeAt modeAt,
                            uint8_t tertiary = configuredSerial3Protocol())
{
    if (!isValidSerialProtocolPair(primary, secondary)) return false;
#if defined(HAS_SERIAL3)
    if (tertiary > PROTOCOL_SERIAL1_SCORPION_TLM) return false;
#else
    if (tertiary != 0) return false;
#endif
    if (isSRXL2Selected(0, primary, secondary, false) && !isValidSRXL2Pin(0, primary, secondary, isAirport, modeAt, tertiary)) return false;
#if defined(PLATFORM_ESP32)
    if (isSRXL2Selected(1, primary, secondary, false) && !isValidSRXL2Pin(1, primary, secondary, isAirport, modeAt, tertiary)) return false;
#endif
    return true;
}
#endif
