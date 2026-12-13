#if defined(PLATFORM_ESP32)

#include "mode_rate.h"
//#include "devGyro.h"
#include "gyro.h"
#include "logging.h"
#include "utils.h"

/**
 * Airplane Normal Mode / Rate Mode
 *
 * This is a basic "wind rejection mode" and counteracts roll and pitch changes.
 *
 * As the channel command increases the correction decreases allowing unlimited
 * angular rates.
 */

void RateController::applyFModeSettings(gyro_mode_t fm)
{
    fm_settings.raw = gyroConfig->GetGyroFMode(GYRO_MODE_RATE)->raw; // Default settings for ALL

    const auto new_fm_settings = gyroConfig->GetGyroFMode(fm); // Get settings for Specific flight Mode

    if (fm == GYRO_MODE_LEVEL_ANGLE || fm == GYRO_MODE_LEVEL_HORIZON ||
        fm == GYRO_MODE_ENVELOPE)
    {
        // Override
        fm_settings.val.maxAnglePitch = new_fm_settings->val.maxAnglePitch;
        fm_settings.val.maxAngleRoll = new_fm_settings->val.maxAngleRoll;
    }
    else
    {
        fm_settings.val.maxAnglePitch = 0;
        fm_settings.val.maxAngleRoll = 0;
    }

    if (fm == GYRO_MODE_LAUNCH)
    {
        fm_settings.val.trimPitch += new_fm_settings->val.trimPitch;
        fm_settings.val.trimRoll += new_fm_settings->val.trimRoll;
    }
    

    if (fm != GYRO_MODE_RATE)
    {
        fm_settings.val.useRate = new_fm_settings->val.useRate;
    }
    else
    {
        fm_settings.val.useRate = true;
    }

    if (fm_settings.val.maxAnglePitch + fm_settings.val.maxAngleRoll > 0)
    {
        DBGLN("Angle Limits: Pitch=%d Roll=%d", (int8_t)fm_settings.val.maxAnglePitch, (int8_t)fm_settings.val.maxAngleRoll);
    }

    if (fm_settings.val.trimPitch != 0 || fm_settings.val.trimRoll != 0)
    {
        DBGLN("Trims: Pitch=%d roll=%d", gyro_trim_decode(fm_settings.val.trimPitch), gyro_trim_decode(fm_settings.val.trimRoll));
    }

    // Convert from Enum Gain Factor to a float number
    const auto gainFactorEnum = (gyro_gain_factor_t) fm_settings.val.gainFactor;
    gainFactor =  gainFactorToFloat(gainFactorEnum);

    // Convert from Enum Stick Pri to a float number
    const auto stickPriEnum =  (gyro_stick_priority_t) fm_settings.val.stickPri; 
    stickPriNum = stickPriToInt(stickPriEnum);
   
    DBGLN("Gyro: Master Gain=[%f] * Gain_Factor=[%f] = %f   StickPr [%d]", 
            gyro.master_gain, gainFactor, gyro.master_gain * gainFactor, stickPriNum);
}

void RateController::initialize(gyro_mode_t mode)
{
    this->mode = mode;
    this->gainFactor = 1.0;
    this->stickPriNum =  1.0;

    float roll_limit = 1.0;
    float pitch_limit = 1.0;
    float yaw_limit = 1.0;

    applyFModeSettings(mode);

    const rx_config_gyro_PID_t *roll_pid_params = gyroConfig->GetGyroPID(GYRO_PID_GROUP_RATE, GYRO_AXIS_ROLL);
    const rx_config_gyro_PID_t *pitch_pid_params = gyroConfig->GetGyroPID(GYRO_PID_GROUP_RATE, GYRO_AXIS_PITCH);
    const rx_config_gyro_PID_t *yaw_pid_params = gyroConfig->GetGyroPID(GYRO_PID_GROUP_RATE, GYRO_AXIS_YAW);

    configure_pid_gains(&pid_roll, roll_pid_params, (int8_t)fm_settings.val.gainRoll, roll_limit, -1.0f * roll_limit);
    configure_pid_gains(&pid_pitch, pitch_pid_params, (int8_t)fm_settings.val.gainPitch, pitch_limit, -1.0f * pitch_limit);
    configure_pid_gains(&pid_yaw, yaw_pid_params, (int8_t)fm_settings.val.gainYaw, yaw_limit, -1.0f * yaw_limit);

    ignore_input[0] = ignore_input[1] = ignore_input[2] = false;
}

void RateController::calculate_pid(float input_rpy[], float gyro_rpy[], float ang_rpy[])
{
    ignore_input[0] = ignore_input[1] = ignore_input[2] = false;

    // Copy parameters to internal class variables, and initialize vars
    for (int8_t axis = 0; axis < 3; axis++)
    {
        RateController::input_rpy[axis] = input_rpy[axis];
        corr[axis] = 0;
        stick_pri[axis] = 0;
    }

    // If this mode don't use Rate? don't compute corrections
    if (!fm_settings.val.useRate)
    {
        pid_roll.reset();
        pid_pitch.reset();
        pid_yaw.reset();
        return;
    }

    calculate_stick_pri(stickPriNum, input_rpy, stick_pri);

    // Adjustment Rate, otherwise it becomes too sensitive
    const float ADJUSTMENT_FACTOR = 0.25f * gainFactor;

    // Desired angular rate is zero
    pid_roll.calculate(0, gyro_rpy[GYRO_AXIS_ROLL] * ADJUSTMENT_FACTOR);
    pid_pitch.calculate(0, gyro_rpy[GYRO_AXIS_PITCH] * ADJUSTMENT_FACTOR);
    pid_yaw.calculate(0, -gyro_rpy[GYRO_AXIS_YAW] * ADJUSTMENT_FACTOR);

    const float total_gain = gyro.master_gain;
    corr[GYRO_AXIS_ROLL] = pid_roll.output * stick_pri[GYRO_AXIS_ROLL] * total_gain;
    corr[GYRO_AXIS_PITCH] = pid_pitch.output * stick_pri[GYRO_AXIS_PITCH] * total_gain;
    corr[GYRO_AXIS_YAW] = pid_yaw.output * stick_pri[GYRO_AXIS_YAW] * total_gain;
}

#if defined(DEBUG_LOG)
void RateController::printState()
{
    char piddebug[128];
    DBGLN("TOTAL MASTER GAIN %f.  IMU: Read Err=%d Int_Err=%d", gyro.master_gain * gainFactor, gyro.ahrs->read_errors, gyro.ahrs->int_errors);
    sprintf(piddebug, "Roll:%5.2f Pitch:%5.2f Yaw:%5.2f", radToDeg(gyro.ahrs->angle_rpy[0]), radToDeg(gyro.ahrs->angle_rpy[1]), radToDeg(gyro.ahrs->angle_rpy[2]));
    DBGLN("Angles:  %s", piddebug);
    sprintf(piddebug, "Roll:%5.2f Pitch:%5.2f Yaw:%5.2f", input_rpy[GYRO_AXIS_ROLL], input_rpy[GYRO_AXIS_PITCH], input_rpy[GYRO_AXIS_YAW]);
    DBGLN("Cmds:    %s", piddebug);

    sprintf(piddebug, "Roll:%5.2f Pitch:%5.2f Yaw:%5.2f", stick_pri[GYRO_AXIS_ROLL], stick_pri[GYRO_AXIS_PITCH], stick_pri[GYRO_AXIS_YAW]);
    DBGLN("StickPri:%s", piddebug);
    sprintf(piddebug, "Roll:%5.2f Pitch:%5.2f Yaw:%5.2f", corr[GYRO_AXIS_ROLL], corr[GYRO_AXIS_PITCH], corr[GYRO_AXIS_YAW]);
    DBGLN("Corr    :%s", piddebug);

    pid_pitch.debug("PID Pitch");
    pid_roll.debug("PID Roll ");
    pid_yaw.debug("PID Yaw  ");
}
#endif

uint16_t RateController::applyCorrection(uint8_t ch, gyro_output_channel_function_t channel_function, float command, bool inverted)
{
    float correction = 0.0;
    if (channel_function == FN_AILERON)
    {
        correction = inverted ? -corr[GYRO_AXIS_ROLL] : corr[GYRO_AXIS_ROLL];
        if (ignore_input[GYRO_AXIS_ROLL])
        {
            command = 0;
        }
    }
    else if (channel_function == FN_ELEVATOR)
    {
        correction = inverted ? -corr[GYRO_AXIS_PITCH] : corr[GYRO_AXIS_PITCH];
        if (ignore_input[GYRO_AXIS_PITCH])
        {
            command = 0;
        }
    }
    else if (channel_function == FN_ELEVON || channel_function == FN_ELEVON_R)
    {
        correction = inverted ? -corr[GYRO_AXIS_PITCH] : corr[GYRO_AXIS_PITCH];                   // Invert elevator if needed
        const auto cor2 = channel_function == FN_ELEVON ? corr[GYRO_AXIS_ROLL] : -corr[GYRO_AXIS_ROLL]; // Invert Aileron depending of Left/Right
        correction = (correction + cor2) / 2;
        if (ignore_input[GYRO_AXIS_PITCH])
        {
            command = 0;
        }
    }
    else if (channel_function == FN_VTAIL || channel_function == FN_VTAIL_R)
    {
        correction = inverted ? -corr[GYRO_AXIS_PITCH] : corr[GYRO_AXIS_PITCH];                // Invert elevator if needed
        const auto cor2 = channel_function == FN_VTAIL ? corr[GYRO_AXIS_YAW] : -corr[GYRO_AXIS_YAW]; // Invert Rud depending of Left/Right
        correction = (correction + cor2) / 2;
        if (ignore_input[GYRO_AXIS_PITCH])
        {
            command = 0;
        }
    }
    else if (channel_function == FN_RUDDER)
    {
        correction = (inverted) ? -corr[GYRO_AXIS_YAW] : corr[GYRO_AXIS_YAW]; // Invert rudder if needed
    }

    return float_to_us(ch, command + correction);
}


#endif
