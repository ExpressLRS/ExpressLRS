#pragma once

#define SPX06_I2C_ADDR                          0x76
#define SPX06_I2C_ADDR_ALT                      0x77
#define SPX06_CHIP_ID_SPL06                     0x10
#define SPX06_CHIP_ID_SPA06                     0x11

#define SPX06_PRESSURE_START_REG                0x00
#define SPX06_PRESSURE_LEN                      3       // 24 bits, 3 bytes
#define SPX06_PRESSURE_B2_REG                   0x00    // Pressure MSB Register
#define SPX06_PRESSURE_B1_REG                   0x01    // Pressure middle byte Register
#define SPX06_PRESSURE_B0_REG                   0x02    // Pressure LSB Register
#define SPX06_TEMPERATURE_START_REG             0x03
#define SPX06_TEMPERATURE_LEN                   3       // 24 bits, 3 bytes
#define SPX06_TEMPERATURE_B2_REG                0x03    // Temperature MSB Register
#define SPX06_TEMPERATURE_B1_REG                0x04    // Temperature middle byte Register
#define SPX06_TEMPERATURE_B0_REG                0x05    // Temperature LSB Register
#define SPX06_PRESSURE_CFG_REG                  0x06    // Pressure config
#define SPX06_TEMPERATURE_CFG_REG               0x07    // Temperature config
#define SPX06_MODE_AND_STATUS_REG               0x08    // Mode and status
#define SPX06_INT_AND_FIFO_CFG_REG              0x09    // Interrupt and FIFO config
#define SPX06_INT_STATUS_REG                    0x0A    // Interrupt and FIFO config
#define SPX06_FIFO_STATUS_REG                   0x0B    // Interrupt and FIFO config
#define SPX06_RST_REG                           0x0C    // Softreset Register
#define SPX06_CHIP_ID_REG                       0x0D    // Chip ID Register
#define SPX06_CALIB_COEFFS_START                0x10
#define SPX06_CALIB_COEFFS_END_SPL06            0x21
#define SPX06_CALIB_COEFFS_END_SPA06            0x24    // adds c31, c40

#define SPX06_CALIB_COEFFS_LEN_SPL06            (SPX06_CALIB_COEFFS_END_SPL06 - SPX06_CALIB_COEFFS_START + 1)
#define SPX06_CALIB_COEFFS_LEN_SPA06            (SPX06_CALIB_COEFFS_END_SPA06 - SPX06_CALIB_COEFFS_START + 1)

// TEMPERATURE_CFG_REG
#define SPX06_TEMP_USE_EXT_SENSOR               (1<<7)  // SPL06 only, on SPA06 this bit is part of TMP_RATE

// MODE_AND_STATUS_REG
#define SPX06_MEAS_PRESSURE                     (1<<0)  // measure pressure
#define SPX06_MEAS_TEMPERATURE                  (1<<1)  // measure temperature

#define SPX06_MEAS_CFG_CONTINUOUS               (1<<2)
#define SPX06_MEAS_CFG_PRESSURE_RDY             (1<<4)
#define SPX06_MEAS_CFG_TEMPERATURE_RDY          (1<<5)
#define SPX06_MEAS_CFG_SENSOR_RDY               (1<<6)
#define SPX06_MEAS_CFG_COEFFS_RDY               (1<<7)

// INT_AND_FIFO_CFG_REG
#define SPX06_PRESSURE_RESULT_BIT_SHIFT         (1<<2)  // necessary for pressure oversampling > 8
#define SPX06_TEMPERATURE_RESULT_BIT_SHIFT      (1<<3)  // necessary for temperature oversampling > 8

#define SPX06_MEASUREMENT_TIME(oversampling)   ((2 + (unsigned)(oversampling * 1.6)) + 1) // ms
