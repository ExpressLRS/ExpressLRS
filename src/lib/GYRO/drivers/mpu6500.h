#pragma once

#include "imu_driver.h"

// MPU-6500 (I2C) driver.
//
// Mostly register compatible with the MPU-6050, but differs in:
//  - WHO_AM_I = 0x70 (MPU-6050: 0x68)
//  - separate accelerometer DLPF register (ACCEL_CONFIG2, 0x1D)
//  - SIGNAL_PATH_RESET sequence after device reset
// See betaflight src/main/drivers/accgyro/accgyro_mpu6500.c

class IMU_MPU6500 : public IMU_Driver_I2C
{
    using IMU_Driver_I2C::IMU_Driver_I2C;

public:
    ~IMU_MPU6500() override = default;
    const char *GetMPUName() override;
    bool initialize() override;
    void start() override;

    bool isDataReady() override;
    bool rawRead(int16_t *ax, int16_t *ay, int16_t *az, int16_t *gx, int16_t *gy, int16_t *gz) override;

    // Number of WHO_AM_I attempts per I2C address (use 1 for a quick auto-detect probe)
    void setProbeRetries(uint8_t n) { probeRetries = n; }

private:
    uint8_t probeRetries = 5;
};
