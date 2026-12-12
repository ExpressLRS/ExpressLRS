#pragma once

#include "targets.h"

#if defined(TARGET_RX) && defined(PLATFORM_ESP32)
#include "common.h"
#include "config.h"
#include "SerialIO.h"

/**
 * @brief A secondary serial port of the receiver: Serial2 on UART1, and Serial3 on UART2 where
 * the chip has one. Its pins are the target's dedicated pins, or else the outputs set to its
 * RX/TX modes, each on its own, and it runs one of the eSerial1Protocol protocols.
 */
class SecondarySerial
{
public:
    using ProtocolGetter = eSerial1Protocol (RxConfig::*)() const;

    SecondarySerial(HardwareSerial &uart, uint8_t uartNum, const char *name,
                    eServoOutputMode rxMode, eServoOutputMode txMode,
                    nameType hardwareRxPin, nameType hardwareTxPin, ProtocolGetter getProtocol)
        : uart(uart), uartNum(uartNum), name(name), rxMode(rxMode), txMode(txMode),
          hardwareRxPin(hardwareRxPin), hardwareTxPin(hardwareTxPin), protocolGetter(getProtocol)
    {}

    // Start the configured protocol on the configured pins, if it has the pins it needs
    void setup();
    // Stop the protocol and release the pins
    void shutdown();
    void reconfigure() { shutdown(); setup(); }

    eSerial1Protocol getProtocol() const { return (config.*protocolGetter)(); }
    eServoOutputMode getRxMode() const { return rxMode; }
    eServoOutputMode getTxMode() const { return txMode; }

    // The running protocol, nullptr if none
    SerialIO *io = nullptr;

private:
    int8_t getPin(nameType hardwarePin, eServoOutputMode mode) const;
    bool hasRequiredPins(eSerial1Protocol protocol, int8_t rxPin, int8_t txPin) const;
    SerialIO *startProtocol(eSerial1Protocol protocol, int8_t rxPin, int8_t txPin);

    HardwareSerial &uart;
    const uint8_t uartNum;
    const char *const name;
    const eServoOutputMode rxMode;
    const eServoOutputMode txMode;
    const nameType hardwareRxPin;
    const nameType hardwareTxPin;
    const ProtocolGetter protocolGetter;
};

// Serial2 (UART1)
extern SecondarySerial serial1Port;
#if defined(HAS_SERIAL3)
// Serial3 (UART2)
extern SecondarySerial serial2Port;
#endif

#endif
