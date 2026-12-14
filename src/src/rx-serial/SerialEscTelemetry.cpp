#include "SerialEscTelemetry.h"

#if defined(TARGET_RX) || defined(UNIT_TEST)

#include "CRSFRouter.h"
#include "common.h"
#include "crsf_protocol.h"

namespace
{
constexpr uint8_t SIZE_8BIT = 1;
constexpr uint8_t SIZE_16BIT = 2;
constexpr uint8_t SIZE_24BIT = 3;

constexpr uint8_t RPM_SOURCE_ID = 0;           // Motor 1
constexpr uint8_t TEMPERATURE_SOURCE_ID = 0;   // FC / all ESCs
constexpr uint8_t BEC_VOLTAGE_SOURCE_ID = 129; // Volt sensor 1

constexpr uint8_t SLOW_TELEMETRY_INTERVAL = 5;
}

void SerialEscTelemetry::scheduleTelemetry()
{
    ++validFrameCount;

    // Battery and RPM are sent on alternating frames. Temperature and BEC voltage
    // are interleaved at a lower rate to avoid consuming the telemetry link.
    if (decoded.hasVoltage && (validFrameCount & 1U) != 0)
    {
        sendCRSFbattery();
    }
    else if (decoded.hasRpm)
    {
        sendCRSFrpm();
    }

    if (validFrameCount % SLOW_TELEMETRY_INTERVAL == 0)
    {
        if (decoded.hasTemperature && (sendTemperatureNext || !decoded.hasBecVoltage))
        {
            sendCRSFtemp();
        }
        else if (decoded.hasBecVoltage)
        {
            sendCRSFbecVoltage();
        }
        sendTemperatureNext = !sendTemperatureNext;
    }
}

void SerialEscTelemetry::sendCRSFbattery()
{
    crsfBatterySensorDetected = true;

    // Pack voltage, current and consumed capacity share the standard CRSF battery sensor.
    CRSF_MK_FRAME_T(crsf_sensor_battery_t) crsfBattery {};
    // Only sent with a voltage, so a missing pack voltage never shows as 0 V. The battery
    // sensor has no way to mark a value as missing, so missing current or capacity is sent as 0.
    crsfBattery.p.voltage = htobe16(decoded.voltageDeciVolts);
    crsfBattery.p.current = htobe16(decoded.hasCurrent ? decoded.currentDeciAmps : 0);
    crsfBattery.p.capacity = toBigEndian24(decoded.hasConsumedMah ? decoded.consumedMah : 0);
    crsfBattery.p.remaining = 0;

    crsfRouter.SetHeaderAndCrc(&crsfBattery.h, CRSF_FRAMETYPE_BATTERY_SENSOR,
        CRSF_FRAME_SIZE(sizeof(crsf_sensor_battery_t)));
    crsfRouter.deliverMessageTo(CRSF_ADDRESS_RADIO_TRANSMITTER, &crsfBattery.h);
}

void SerialEscTelemetry::sendCRSFrpm()
{
    CRSF_MK_FRAME_T(crsf_sensor_rpm_t) crsfRpm {};
    crsfRpm.p.source_id = RPM_SOURCE_ID;
    crsfRpm.p.rpm0 = toBigEndian24(decoded.rpm);

    constexpr uint8_t payloadSize = SIZE_8BIT + SIZE_24BIT;
    crsfRouter.SetHeaderAndCrc(&crsfRpm.h, CRSF_FRAMETYPE_RPM, CRSF_FRAME_SIZE(payloadSize));
    crsfRouter.deliverMessageTo(CRSF_ADDRESS_RADIO_TRANSMITTER, &crsfRpm.h);
}

void SerialEscTelemetry::sendCRSFtemp()
{
    CRSF_MK_FRAME_T(crsf_sensor_temp_t) crsfTemperature {};
    crsfTemperature.p.source_id = TEMPERATURE_SOURCE_ID;
    crsfTemperature.p.temperature[0] = htobe16(decoded.temperatureDeciCelsius);

    constexpr uint8_t payloadSize = SIZE_8BIT + SIZE_16BIT;
    crsfRouter.SetHeaderAndCrc(&crsfTemperature.h, CRSF_FRAMETYPE_TEMP, CRSF_FRAME_SIZE(payloadSize));
    crsfRouter.deliverMessageTo(CRSF_ADDRESS_RADIO_TRANSMITTER, &crsfTemperature.h);
}

void SerialEscTelemetry::sendCRSFbecVoltage()
{
    // Source IDs 128 and above are shown as independent Volt sensors by EdgeTX.
    CRSF_MK_FRAME_T(crsf_sensor_cells_t) crsfBecVoltage {};
    crsfBecVoltage.p.source_id = BEC_VOLTAGE_SOURCE_ID;
    crsfBecVoltage.p.cell[0] = htobe16(decoded.becMillivolts);

    constexpr uint8_t payloadSize = SIZE_8BIT + SIZE_16BIT;
    crsfRouter.SetHeaderAndCrc(&crsfBecVoltage.h, CRSF_FRAMETYPE_CELLS, CRSF_FRAME_SIZE(payloadSize));
    crsfRouter.deliverMessageTo(CRSF_ADDRESS_RADIO_TRANSMITTER, &crsfBecVoltage.h);
}

uint16_t SerialEscTelemetry::readU16LE(const uint8_t *data)
{
    return static_cast<uint16_t>(data[0]) |
        static_cast<uint16_t>(data[1]) << 8U;
}

uint32_t SerialEscTelemetry::toBigEndian24(uint32_t value)
{
#if (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    return value;
#else
    return __builtin_bswap32(value) >> 8;
#endif
}

#endif
