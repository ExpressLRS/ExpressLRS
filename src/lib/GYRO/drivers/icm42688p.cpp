#include "targets.h"

#if defined(PLATFORM_ESP32)
#include "icm42688p.h"
#include "icm42688p_regs.h"
#include "logging.h"

static void icm42688pSetBank(IMU_Driver *driver, uint8_t bank)
{
    driver->writeRegister(ICM42688P_REG_BANK_SEL, bank);
}

static bool icm42688pDetect(IMU_Driver *driver)
{
    icm42688pSetBank(driver, ICM42688P_BANK_0);
    delay(1);

    uint8_t id = 0;
    bool ok = driver->readRegister(ICM42688P_REG_WHO_AM_I, &id, 1);
    DBGLN("ICM42688P Id returned = 0x%x", id);

    return ok && (id == ICM42688P_WHO_AM_I_VAL);
}

static void icm42688pConfig(IMU_Driver *driver, bool isI2C)
{
    icm42688pSetBank(driver, ICM42688P_BANK_0);

    // Soft reset
    driver->writeRegister(ICM42688P_REG_DEVICE_CONFIG, ICM42688P_DEVICE_CONFIG_SOFT_RESET, 2);

    // Turn off Gyro and Accel before configuring filters/banks
    driver->writeRegister(ICM42688P_REG_PWR_MGMT0, ICM42688P_PWR_MGMT0_ALL_OFF);
    delayMicroseconds(250);

    // Disable unused serial interface (prevents accidental mode switching)
    if (isI2C)
    {
        driver->writeRegister(ICM42688P_REG_INTF_CONFIG0, ICM42688P_INTF_CONFIG0_UI_SIFS_CFG_DISABLE_SPI);
    }
    else
    {
        driver->writeRegister(ICM42688P_REG_INTF_CONFIG0, ICM42688P_INTF_CONFIG0_UI_SIFS_CFG_DISABLE_I2C);
    }

    // Configure Gyro Anti-Alias Filter (AAF) in Bank 1 (~258Hz 3dB BW, per Betaflight)
    // DELT = 6 (0x06), DELTSQR = 36 (0x0024), BITSHIFT = 10 (0x0A)
    icm42688pSetBank(driver, ICM42688P_BANK_1);
    driver->writeRegister(ICM42688P_REG_GYRO_CONFIG_STATIC3, 0x06);
    driver->writeRegister(ICM42688P_REG_GYRO_CONFIG_STATIC4, 0x24);
    driver->writeRegister(ICM42688P_REG_GYRO_CONFIG_STATIC5, (0x0A << 4) | 0x00);

    // Configure Accel Anti-Alias Filter (AAF) in Bank 2 (~258Hz 3dB BW, per Betaflight)
    icm42688pSetBank(driver, ICM42688P_BANK_2);
    driver->writeRegister(ICM42688P_REG_ACCEL_CONFIG_STATIC2, (0x06 << 1));
    driver->writeRegister(ICM42688P_REG_ACCEL_CONFIG_STATIC3, 0x24);
    driver->writeRegister(ICM42688P_REG_ACCEL_CONFIG_STATIC4, (0x0A << 4) | 0x00);

    // Return to Bank 0 for sensor & interrupt setup
    icm42688pSetBank(driver, ICM42688P_BANK_0);

    // Gyro: +/-2000 dps, 1kHz ODR
    driver->writeRegister(ICM42688P_REG_GYRO_CONFIG0, ICM42688P_GYRO_FS_2000DPS | ICM42688P_GYRO_ODR_1KHZ);

    // Accel: +/-16G, 1kHz ODR
    driver->writeRegister(ICM42688P_REG_ACCEL_CONFIG0, ICM42688P_ACCEL_FS_16G | ICM42688P_ACCEL_ODR_1KHZ);

    // UI Low-Pass Filter bandwidth: ODR/10 (~100Hz) for both Gyro & Accel
    driver->writeRegister(ICM42688P_REG_GYRO_ACCEL_CONFIG0, ICM42688P_ACCEL_UI_FILT_BW_ODR_10 | ICM42688P_GYRO_UI_FILT_BW_ODR_10);

    // Configure INT1: Push-pull, active high, pulsed
    driver->writeRegister(ICM42688P_REG_INT_CONFIG, ICM42688P_INT_CONFIG_INT1_PUSH_PULL | ICM42688P_INT_CONFIG_INT1_ACTIVE_HIGH);
    driver->writeRegister(ICM42688P_REG_INT_CONFIG1, ICM42688P_INT_CONFIG1_DEFAULT);
    driver->writeRegister(ICM42688P_REG_INT_SOURCE0, ICM42688P_INT_SOURCE0_DRDY_INT1_EN);

    // Enable Gyro and Accel in Low-Noise (LN) mode
    driver->writeRegister(ICM42688P_REG_PWR_MGMT0, ICM42688P_PWR_MGMT0_GYRO_LN | ICM42688P_PWR_MGMT0_ACCEL_LN);
    // Datasheet requires >=200us after PWR_MGMT0 mode change and ~45ms gyro startup time
    delay(50);
}

static bool icm42688pInit(IMU_Driver *driver)
{
    bool found = false;

    for (int8_t i = 0; i < 5; i++)
    {
        if (icm42688pDetect(driver))
        {
            found = true;
            break;
        }
        vTaskDelay(50 * portTICK_PERIOD_MS);
    }

    if (!found)
    {
        DBGLN("ICM42688P not found!");
        return false;
    }

    DBGLN("ICM42688P found!!");

    driver->gyroSampleRate = 1000;
    driver->period_us = (1000000 / driver->gyroSampleRate);

    driver->accScaleG = 16.0f / 32768.0f;
    driver->acc1G_adc = 32768.0f / 16.0f;

    driver->gyroScaleDeg = 2000.0f / 32768.0f;
    driver->gyroScaleRad = radians(driver->gyroScaleDeg);

    return true;
}

static bool icm42688pAccGyroDataReady(IMU_Driver *driver)
{
    uint8_t status = driver->readRegister(ICM42688P_REG_INT_STATUS);
    return (status & ICM42688P_INT_STATUS_DATA_RDY) != 0;
}

static bool icm42688pAccGyroRead(IMU_Driver *driver, int16_t *ax, int16_t *ay, int16_t *az, int16_t *gx, int16_t *gy, int16_t *gz)
{
    // Burst read 12 bytes from ACCEL_DATA_X1 (0x1F) through GYRO_DATA_Z0 (0x2A)
    // Data is signed big-endian (MSB first)
    uint8_t data[12];
    bool ok = driver->readRegister(ICM42688P_REG_ACCEL_DATA_X1, data, sizeof(data));

    if (ok)
    {
        *ax = static_cast<int16_t>((static_cast<uint16_t>(data[0]) << 8) | data[1]);
        *ay = static_cast<int16_t>((static_cast<uint16_t>(data[2]) << 8) | data[3]);
        *az = static_cast<int16_t>((static_cast<uint16_t>(data[4]) << 8) | data[5]);

        *gx = static_cast<int16_t>((static_cast<uint16_t>(data[6]) << 8) | data[7]);
        *gy = static_cast<int16_t>((static_cast<uint16_t>(data[8]) << 8) | data[9]);
        *gz = static_cast<int16_t>((static_cast<uint16_t>(data[10]) << 8) | data[11]);
    }
    else
    {
        *ax = *ay = *az = 0;
        *gx = *gy = *gz = 0;
    }

    return ok;
}

// ---------------- SPI Driver ----------------

const char *IMU_ICM42688P_SPI::GetMPUName()
{
    return "ICM42688P";
}

bool IMU_ICM42688P_SPI::initialize()
{
    cs_pin = GPIO_PIN_GYRO_NSS;
    int_pin = GPIO_PIN_GYRO_INT;
    DBGLN("ICM42688P(SPI) NSS Pin=%d, INT Pin=%d", cs_pin, int_pin);

    pinMode(cs_pin, OUTPUT);
    digitalWrite(cs_pin, HIGH);

    // Use conservative 1 MHz SPI clock during detection & register configuration
    _spiSettings = SPISettings(1000000, MSBFIRST, SPI_MODE3);

    if (int_pin != UNDEF_PIN)
    {
        setupInterrupt(int_pin);
    }

    DBGLN("Detecting ICM42688P (SPI)");
    if (icm42688pInit(this))
    {
        icm42688pConfig(this, false);
        // Switch to 10 MHz SPI clock for fast sensor data reads
        _spiSettings = SPISettings(10000000, MSBFIRST, SPI_MODE3);
        setInterruptReceived(true);
        return true;
    }
    return false;
}

void IMU_ICM42688P_SPI::start()
{
    DBGLN("ICM42688P(SPI) Start");
    setInterruptReceived(true);
}

bool IMU_ICM42688P_SPI::isDataReady()
{
    const auto now = micros();
    static auto last_ready = micros();

    if (int_pin != UNDEF_PIN)
    {
        bool ready = interruptReceived();
        if (!ready)
        {
            if (now > last_ready + period_us * 2)
            {
                non_ready_errors++;
                ready = true;
            }
        }
        else
        {
            last_ready = now;
        }
        return ready;
    }
    else
    {
        return icm42688pAccGyroDataReady(this);
    }
}

bool IMU_ICM42688P_SPI::rawRead(int16_t *ax, int16_t *ay, int16_t *az, int16_t *gx, int16_t *gy, int16_t *gz)
{
    setInterruptReceived(false);
    return icm42688pAccGyroRead(this, ax, ay, az, gx, gy, gz);
}

// ---------------- I2C Driver ----------------

const char *IMU_ICM42688P_I2C::GetMPUName()
{
    return "ICM42688P";
}

bool IMU_ICM42688P_I2C::initialize()
{
    IMU_Driver_I2C::initialize();
    wire->setClock(400000);
    wire->setTimeOut(2);

    const uint8_t addr[2] = {ICM42688P_I2C_ADDR_LOW, ICM42688P_I2C_ADDR_HIGH};
    for (uint8_t i = 0; i < 2; i++)
    {
        m_address = addr[i];
        DBGLN("Detecting ICM42688P (I2C) Addr=0x%x", m_address);
        if (icm42688pInit(this))
        {
            icm42688pConfig(this, true);
            return true;
        }
    }
    return false;
}

void IMU_ICM42688P_I2C::start()
{
    DBGLN("ICM42688P(I2C) Start");
    setInterruptReceived(true);
}

bool IMU_ICM42688P_I2C::isDataReady()
{
    return icm42688pAccGyroDataReady(this);
}

bool IMU_ICM42688P_I2C::rawRead(int16_t *ax, int16_t *ay, int16_t *az, int16_t *gx, int16_t *gy, int16_t *gz)
{
    setInterruptReceived(false);
    return icm42688pAccGyroRead(this, ax, ay, az, gx, gy, gz);
}

#endif
