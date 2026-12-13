#if defined(PLATFORM_ESP32)
#include "mode_level_horizon.h"
//#include "devGyro.h"
//#include "gyro.h"
//#include "gyro_types.h"
#include "logging.h"

/**
 * Airplane Level/Stable Mode
 *
 * This mode tries to keep the plane flying level (pitch/roll) when there is no
 * stick input.
 */

void LevelHorizonController::initialize(gyro_mode_t mode)
{
    RateController::initialize(mode);

    fm_horizon_settings.raw = gyroConfig->GetGyroFMode(mode)->raw; // Default settings for ALL

    const rx_config_gyro_PID_t *roll_pid_params = gyroConfig->GetGyroPID(GYRO_PID_GROUP_ANGLE, GYRO_AXIS_ROLL);
    const rx_config_gyro_PID_t *pitch_pid_params = gyroConfig->GetGyroPID(GYRO_PID_GROUP_ANGLE, GYRO_AXIS_PITCH);

    constexpr float roll_limit = 1.0f;
    constexpr float pitch_limit = 1.0f;

    configure_pid_gains(&pid_angle_roll, roll_pid_params, (int8_t)fm_horizon_settings.val.gainRoll, roll_limit, -roll_limit);
    configure_pid_gains(&pid_angle_pitch, pitch_pid_params, (int8_t)fm_horizon_settings.val.gainPitch, pitch_limit, -pitch_limit);

    ignore_input[0] = ignore_input[1] = ignore_input[2] = false;
}

void LevelHorizonController::calculate_pid(float input_rpy[], float gyro_rpy[], float ang_rpy[])
{
    RateController::calculate_pid(input_rpy, gyro_rpy, ang_rpy);

    // Get Pitch/Roll angles
    float pitch_angle = -ang_rpy[GYRO_AXIS_PITCH];
    const float roll_angle = ang_rpy[GYRO_AXIS_ROLL];

    if (isInverted(ang_rpy))
    {
        // The pitch seems to be reported the same even when it is inverted in the roll axis
        pitch_angle = -pitch_angle; // reverse pitch
    }

    // Setpoints is trying to get it back to Level (0,0) - trims
    const float setpoint_pitch = 0 - degToRad(gyro_trim_decode(fm_settings.val.trimPitch));
    const float setpoint_roll = 0 - degToRad(gyro_trim_decode(fm_settings.val.trimRoll));

    pid_angle_pitch.calculate(setpoint_pitch, pitch_angle);
    pid_angle_roll.calculate(setpoint_roll, roll_angle);

    if (isInverted(ang_rpy))
    {
        pid_angle_pitch.reset();               // don't apply elevator corrections if inverted
    }

    if (isHighPitch(ang_rpy))
    {
        pid_angle_roll.reset();               // Roll does not work that well in high pitch angles (80 deg)
    }

    const auto stickPriEnum =  (gyro_stick_priority_t) fm_horizon_settings.val.stickPri; 
    stickPriNum = stickPriToInt(stickPriEnum);

    calculate_stick_pri(stickPriNum, input_rpy, stick_pri);   // Use a Stick Priority for this mode

    // Combined stick priority, so that both axis has to be inside the range to apply to auto-level
    auto min_stick_pri =  min(stick_pri[GYRO_AXIS_ROLL], stick_pri[GYRO_AXIS_PITCH]);

    // Add angle correction to rate corrections but also weight based on stick-priority 
    corr[GYRO_AXIS_ROLL] += pid_angle_roll.output * min_stick_pri;
    corr[GYRO_AXIS_PITCH] += pid_angle_pitch.output * min_stick_pri;
}

#if defined(DEBUG_LOG)
void LevelHorizonController::printState()
{
    RateController::printState();
    DBGLN("IsInverted = %d,  IsHighPitch=%d", isInverted(gyro.ahrs->angle_rpy), isHighPitch(gyro.ahrs->angle_rpy));
    DBGLN("IgnoreCmd:  Roll:%d Pitch:%d ", ignore_input[GYRO_AXIS_ROLL], ignore_input[GYRO_AXIS_PITCH]);
    DBGLN("Ang Corr:   Roll:%f Pitch:%f", pid_angle_roll.output, pid_angle_pitch.output);
}
#endif // DEBUG_LOG

#endif
