#include "targets.h"

#if defined(PLATFORM_ESP32)
#include "logging.h"
#include "mpu6500.h"
#include "mpu6500_regs.h"
#include <Wire.h>

#define I2C_MASTER_FREQ_HZ 400000

static uint8_t accScaleCode, gyroScaleCode;
static const char *chipName = "MPU6500";

const char *IMU_MPU6500::GetMPUName()
{
    return chipName;
}

static bool testConnection(IMU_Driver *mpu)
{
    uint8_t id = 0;
    bool ok = mpu->readRegister(MPU6500_RA_WHO_AM_I, &id, 1);
    DBGLN("Gyro Id returned = 0x%x", id);

    switch (id)
    {
    case MPU6500_WHO_AM_I_CONST:
        chipName = "MPU6500";
        break;
    case MPU9250_WHO_AM_I_CONST:
        chipName = "MPU9250";
        break;
    case MPU9255_WHO_AM_I_CONST:
        chipName = "MPU9255";
        break;
    case MPU6515_WHO_AM_I_CONST:
        chipName = "MPU6515";
        break;
    default:
        return false;
    }
    return ok;
}

bool IMU_MPU6500::initialize()
{
    IMU_Driver_I2C::initialize();
    wire->setClock(I2C_MASTER_FREQ_HZ);
    wire->setTimeOut(2);
    const uint8_t addr[2] = {MPU6500_ADDRESS_AD0_LOW, MPU6500_ADDRESS_AD0_HIGH};

    bool found = false;
    for (int8_t a = 0; a < 2; a++)
    {
        m_address = addr[a];
        DBGLN("Detecting MPU6500 (I2C) Addr=0x%x", m_address);

        for (int8_t i = 0; i < probeRetries; i++)
        {
            if (testConnection(this))
            {
                found = true;
                break;
            }
            if (i + 1 < probeRetries)
                delay(50);
        }

        if (found)
            break;
    }

    if (!found)
    {
        DBGLN("MPU6500 not found!");
        return false;
    }

    gyroSampleRate = 1000; // DLPF enabled -> 1 kHz internal sample rate, SMPLRT_DIV = 0
    period_us = (1000000 / gyroSampleRate);

    accScaleCode = MPU6500_ACCEL_FS_16; // Acceleration 16G
    accScaleG = 16 / 32768.0;           //   multiply adc by this to get Gs
    acc1G_adc = 32768.0 / 16;           //   1G in adc value

    gyroScaleCode = MPU6500_GYRO_FS_2000;
    gyroScaleDeg = 2000.0 / 32768.0;      //   multiply adc by this to get deg/s
    gyroScaleRad = radians(gyroScaleDeg); //   multiply adc by this to get rad/s

    // Reset device and wait for it to come back (datasheet: 100 ms)
    writeRegister(MPU6500_RA_PWR_MGMT_1, 1 << MPU6500_PWR1_DEVICE_RESET_BIT);
    vTaskDelay(100 * portTICK_PERIOD_MS);

    // Reset gyro/accel/temp analog signal paths (recommended after H_RESET)
    writeRegister(MPU6500_RA_SIGNAL_PATH_RESET, MPU6500_SIGNAL_PATH_RESET_ALL);
    vTaskDelay(100 * portTICK_PERIOD_MS);

    // No sleep, clock source = PLL with X gyro reference
    writeRegister(MPU6500_RA_PWR_MGMT_1,
                  (0 << MPU6500_PWR1_SLEEP_BIT) | (MPU6500_CLOCK_PLL_XGYRO << MPU6500_PWR1_CLKSEL_BIT));

    // All accel and gyro axes enabled
    writeRegister(MPU6500_RA_PWR_MGMT_2, 0x00);

    // Sample rate divider 0 -> 1 kHz output rate
    writeRegister(MPU6500_RA_SMPLRT_DIV, 0x00);

    // Accel range 16G
    writeRegister(MPU6500_RA_ACCEL_CONFIG, accScaleCode << MPU6500_ACONFIG_AFS_SEL_BIT);

    // Gyro range 2000 deg/s, FCHOICE_B = 00 (DLPF enabled)
    writeRegister(MPU6500_RA_GYRO_CONFIG, gyroScaleCode << MPU6500_GCONFIG_FS_SEL_BIT);

    // Gyro DLPF 41 Hz (1 kHz sample rate)
    writeRegister(MPU6500_RA_CONFIG, MPU6500_DLPF_BW_41 << MPU6500_CFG_DLPF_CFG_BIT);

    // Accel DLPF 44.8 Hz (ACCEL_FCHOICE_B = 0, 1 kHz sample rate)
    writeRegister(MPU6500_RA_ACCEL_CONFIG2, MPU6500_ACCEL_DLPF_BW_45 << MPU6500_ACONFIG2_A_DLPF_CFG_BIT);

    // Raw data ready flag (read by polling INT_STATUS, INT pin not used)
    writeRegister(MPU6500_RA_INT_ENABLE, 1 << MPU6500_RAW_DATA_RDY_BIT);

    return true;
}

void IMU_MPU6500::start()
{
    DBGLN("%s Start", chipName);
}

bool IMU_MPU6500::isDataReady()
{
    uint8_t status = 0;
    const bool readOk = readRegister(MPU6500_RA_INT_STATUS, &status, 1);
    return readOk && ((status & (1 << MPU6500_RAW_DATA_RDY_BIT)) != 0);
}

bool IMU_MPU6500::rawRead(int16_t *ax, int16_t *ay, int16_t *az, int16_t *gx, int16_t *gy, int16_t *gz)
{
    uint8_t buffer[14];

    // Burst read: ACCEL (6) + TEMP (2) + GYRO (6)
    const bool readOk = readRegister(MPU6500_RA_ACCEL_XOUT_H, buffer, 14);

    if (readOk)
    {
        *ax = static_cast<int16_t>((buffer[0] << 8) | buffer[1]);
        *ay = static_cast<int16_t>((buffer[2] << 8) | buffer[3]);
        *az = static_cast<int16_t>((buffer[4] << 8) | buffer[5]);
        *gx = static_cast<int16_t>((buffer[8] << 8) | buffer[9]);
        *gy = static_cast<int16_t>((buffer[10] << 8) | buffer[11]);
        *gz = static_cast<int16_t>((buffer[12] << 8) | buffer[13]);
    }
    else
    {
        *ax = *ay = *az = 0;
        *gx = *gy = *gz = 0;
    }

    return readOk;
}

#endif
