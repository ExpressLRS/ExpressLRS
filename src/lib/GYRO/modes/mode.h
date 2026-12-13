#pragma once
#include "gyro_config.h"
#include "pid.h"

extern GyroConfig *gyroConfig;

class Mode_Base
{
public:
    float gainFactor = 1.0;
    virtual ~Mode_Base() = default;
    virtual void initialize(gyro_mode_t mode);
    virtual void calculate_pid(float input_rpt[], float gyro_rpy[], float ang_rpy[]);
#if defined(DEBUG_LOG)
    virtual void printState();
#endif
    virtual uint16_t applyCorrection(uint8_t ch, gyro_output_channel_function_t channel_function, float command, bool inverted);

protected:
    gyro_mode_t mode = GYRO_MODE_OFF;
    rx_config_gyro_fmode_t fm_settings {};
    gyro_stick_priority_t stick_priority = STICK_PRIORITY_100;

    float input_rpy[3] {};
    float stick_pri[3] {};
    bool ignore_input[3] {};
    float corr[3] {};

    uint8_t stickPriNum = 100;

    static bool isInverted(float angle_rpy[]);
    static bool isHighPitch(float angle_rpy[]);
    static void configure_pid_gains(PID *pid, const rx_config_gyro_PID_t *pid_params, int8_t gain,float max, float min);
    static void calculate_stick_pri(uint8_t stickPriNum, float input_rpt[], float stick_pri[]);
    static float gainFactorToFloat(gyro_gain_factor_t gainFactorEnum);
    static uint8_t stickPriToInt(gyro_stick_priority_t stickPriEnum);
};