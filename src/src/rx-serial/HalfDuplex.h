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
    // Disconnect the pin from the UART RX input. HardwareSerial::end() only detaches the pins it
    // was begun with, and a half-duplex UART is begun without an RX pin, so the route set by
    // setRX() would stay and loop the next protocol's TX output back into its RX.
    ~HalfDuplex();
    HalfDuplex(const HalfDuplex &) = delete;
    HalfDuplex &operator=(const HalfDuplex &) = delete;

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
