#pragma once
#include "mode.h"

class RateController : public Mode_Base
{
public:
    RateController() = default;
    void initialize(gyro_mode_t mode) override;

    void applyFModeSettings(gyro_mode_t fm);
    void calculate_pid(float input_rpy[], float gyro_rpy[], float ang_rpy[]) override;
    uint16_t applyCorrection(uint8_t ch, gyro_output_channel_function_t channel_function, float command, bool inverted) override;
#if defined(DEBUG_LOG)
    void printState() override;
#endif
protected:
    PID pid_roll, pid_pitch, pid_yaw;
};
