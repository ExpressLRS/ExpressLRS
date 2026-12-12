#pragma once

#include "targets.h"

#if defined(PLATFORM_ESP32)
/**
 * @brief One GPIO switched between the TX output and the RX input of a UART, for protocols
 * that send and receive on the same wire (HoTT telemetry, Tramp, SmartAudio)
 */
class HalfDuplex
{
public:
    HalfDuplex(int8_t pin, uint8_t uartNum);

    // Route the UART TX output to the pin, idle level high
    void setTX() const;
    // Route the pin to the UART RX input, with pull-up
    void setRX() const;
    // True once the UART has shifted out everything written to it
    bool isTxIdle() const;

private:
    int8_t pin;
    uint8_t uartNum;
    uint8_t txSignal;
    uint8_t rxSignal;
};
#endif
