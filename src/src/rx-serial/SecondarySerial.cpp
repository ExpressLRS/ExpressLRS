#include "SecondarySerial.h"

#if defined(TARGET_RX) && defined(PLATFORM_ESP32)
#include "logging.h"
#include "options.h"
#include "SerialCRSF.h"
#include "SerialDisplayport.h"
#include "SerialGPS.h"
#include "SerialHoTT_TLM.h"
#include "SerialSBUS.h"
#include "SerialScorpion_TLM.h"
#include "SerialSmartAudio.h"
#include "SerialSUMD.h"
#include "SerialSRXL2.h"
#include "SerialTramp.h"

SecondarySerial serial1Port(Serial1, 1, "Serial2", somSerial1RX, somSerial1TX,
                            HARDWARE_serial1_rx, HARDWARE_serial1_tx, &RxConfig::GetSerial1Protocol);
#if defined(HAS_SERIAL3)
SecondarySerial serial2Port(Serial2, 2, "Serial3", somSerial2RX, somSerial2TX,
                            HARDWARE_serial2_rx, HARDWARE_serial2_tx, &RxConfig::GetSerial2Protocol);
#endif

/**
 * @brief The target's dedicated pin if it has one, else the output set to this mode
 */
int8_t SecondarySerial::getPin(nameType hardwarePin, eServoOutputMode mode) const
{
    int8_t pin = hardware_pin(hardwarePin);
    if (pin != UNDEF_PIN)
    {
        return pin;
    }
    for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ch++)
    {
        if (config.GetPwmChannel(ch)->getMode() == mode)
        {
            pin = GPIO_PIN_PWM_OUTPUTS[ch];
        }
    }
    return pin;
}

bool SecondarySerial::hasRequiredPins(eSerial1Protocol protocol, int8_t rxPin, int8_t txPin) const
{
    // Do not start a protocol without the pin it needs. begin() with both pins negative makes
    // the ESP32 core use the UART's default pins, which are radio or PA pins on some targets
    // (e.g. ER12/ER16: GPIO15/16 are the radio MISO/MOSI), and the half-duplex protocols would
    // run on no pin.
    switch (protocol)
    {
        case PROTOCOL_SERIAL1_OFF:
            return true;
        case PROTOCOL_SERIAL1_CRSF:
        case PROTOCOL_SERIAL1_INVERTED_CRSF:
            // Bidirectional, but either direction alone is still useful
            return txPin != UNDEF_PIN || rxPin != UNDEF_PIN;
        case PROTOCOL_SERIAL1_GPS:
        case PROTOCOL_SERIAL1_SCORPION_TLM:
            // RX is required. GPS also uses TX when assigned, to configure the module (UBX, baud, rate),
            // but detects baud rate and NMEA/UBX by listening alone. Scorpion only receives.
            return rxPin != UNDEF_PIN;
        default:
            // Transmit only (SBUS, SUMD, DisplayPort) or half-duplex on the TX pin (HoTT, Tramp, SmartAudio)
            return txPin != UNDEF_PIN;
    }
}

SerialIO *SecondarySerial::startProtocol(eSerial1Protocol protocol, int8_t rxPin, int8_t txPin)
{
    switch (protocol)
    {
        case PROTOCOL_SERIAL1_OFF:
            return nullptr;
        case PROTOCOL_SERIAL1_CRSF:
            uart.begin(firmwareOptions.uart_baud, SERIAL_8N1, rxPin, txPin, false);
            return new SerialCRSF(uart, uart);
        case PROTOCOL_SERIAL1_INVERTED_CRSF:
            uart.begin(firmwareOptions.uart_baud, SERIAL_8N1, rxPin, txPin, true);
            return new SerialCRSF(uart, uart);
        case PROTOCOL_SERIAL1_SBUS:
        case PROTOCOL_SERIAL1_DJI_RS_PRO:
            uart.begin(100000, SERIAL_8E2, UNDEF_PIN, txPin, true);
            return new SerialSBUS(uart, uart, protocol == PROTOCOL_SERIAL1_DJI_RS_PRO);
        case PROTOCOL_SERIAL1_INVERTED_SBUS:
            uart.begin(100000, SERIAL_8E2, UNDEF_PIN, txPin, false);
            return new SerialSBUS(uart, uart);
        case PROTOCOL_SERIAL1_SUMD:
            uart.begin(115200, SERIAL_8N1, UNDEF_PIN, txPin, false);
            return new SerialSUMD(uart, uart);
        case PROTOCOL_SERIAL1_HOTT_TLM:
            uart.begin(19200, SERIAL_8N2, rxPin, txPin, false);
            return new SerialHoTT_TLM(uart, uart, txPin, uartNum);
        case PROTOCOL_SERIAL1_TRAMP:
            uart.begin(9600, SERIAL_8N1, UNDEF_PIN, txPin, false);
            return new SerialTramp(uart, uart, txPin, uartNum);
        case PROTOCOL_SERIAL1_SMARTAUDIO:
            uart.begin(4800, SERIAL_8N2, UNDEF_PIN, txPin, false);
            return new SerialSmartAudio(uart, uart, txPin, uartNum);
        case PROTOCOL_SERIAL1_MSP_DISPLAYPORT:
            uart.begin(115200, SERIAL_8N1, UNDEF_PIN, txPin, false);
            return new SerialDisplayport(uart, uart);
        case PROTOCOL_SERIAL1_GPS:
            // Without a TX pin (or with it shared with RX) the GPS can be read but not configured
            uart.begin(115200, SERIAL_8N1, rxPin, txPin, false);
            return new SerialGPS(uart, txPin == rxPin ? UNDEF_PIN : txPin);
        case PROTOCOL_SERIAL1_SCORPION_TLM:
            uart.begin(38400, SERIAL_8N1, rxPin, txPin, false);
            return new SerialScorpion_TLM(uart, uart);
        case PROTOCOL_SERIAL1_SRXL2:
        case PROTOCOL_SERIAL1_SRXL2_AIR:
            if (uartNum != 1 || isSRXL2Selected(0, config.GetSerialProtocol(), protocol, firmwareOptions.is_airport) ||
                !isValidSRXL2Pin(1, config.GetSerialProtocol(), protocol, firmwareOptions.is_airport,
                    [](uint8_t ch) { return config.GetPwmChannel(ch)->getMode(); }))
                return nullptr;
            return new SerialSRXL2(&uart, &uart, txPin, uartNum);
        default:
            return nullptr;
    }
}

void SecondarySerial::setup()
{
    const int8_t rxPin = getPin(hardwareRxPin, rxMode);
    const int8_t txPin = getPin(hardwareTxPin, txMode);
    const eSerial1Protocol protocol = getProtocol();
    if (!hasRequiredPins(protocol, rxPin, txPin))
    {
        DBGLN("%s protocol %u set without its %s pin", name, (unsigned)protocol, name);
        return;
    }
    io = startProtocol(protocol, rxPin, txPin);
}

void SecondarySerial::shutdown()
{
    if (io != nullptr)
    {
        uart.end();
        delete io;
        io = nullptr;
    }
}
#endif
