#if defined(PLATFORM_ESP32)

#include "mode.h"
//#include "devGyro.h"
#include "gyro.h"
#include "logging.h"
//#include "utils.h"



bool Mode_Base::isInverted(float angle_rpy[])
{
    float angleDeg = radToDeg(fabs(angle_rpy[GYRO_AXIS_ROLL]));
    return angleDeg > 110;
}

bool Mode_Base::isHighPitch(float angle_rpy[])
{
    float angleDeg = radToDeg(fabs(angle_rpy[GYRO_AXIS_PITCH]));
    return angleDeg > 80;
}


void Mode_Base::configure_pid_gains(PID *pid, const rx_config_gyro_PID_t *pid_params, int8_t gain,
                                         float max, float min)
{
    DBG("Config gains: [P=%d I=%d D=%d G=%d] ", pid_params->val.p, pid_params->val.i, pid_params->val.d, (int8_t)gain);
    if (max == 0.0 && min == 0.0)
    {
        // not gyro correction on this axis
        pid->configure(0.0, 0.0, 0.0, 0.0, 0.0);
    }
    else
    {
        const float p = (float)(gain * pid_params->val.p) / 1000.0f;
        const float i = (float)(gain * pid_params->val.i) / 1000.0f;
        const float d = (float)(gain * pid_params->val.d) / 1000.0f;
        DBG("PID: [P=%f I=%f D=%f]", p, i, d);

        pid->configure(p, i, d, max, min);
    }
    DBGLN("");
    pid->reset();
}

void Mode_Base::calculate_stick_pri(uint8_t stickPriNum, float _input_rpt[], float stick_pri[])
{
    // Modulate the correction depending on how much axis stick command
    // The smaller the stick pri, the faster the gyro will stop compensating.
    // Example:  StickPri=100%, if the stick is at 50% to the side, the gyro only contribute 50% of the movement
    // Example:  StickPri=75%, if the stick is at 50% to the side, the gyro only contribute 33% of the movement

    float stickWeight = 100.0f / (float) stickPriNum;

    for (int8_t axis = 0; axis < 3; axis++)
    {
        float percent = (1 - fabs(_input_rpt[axis] * stickWeight));
        if (percent < 0) 
        {
            percent = 0;
        }
        stick_pri[axis] = percent;
    }
}

float Mode_Base::gainFactorToFloat(gyro_gain_factor_t gainFactorEnum) 
{
    float gainFactor = 1.0;
    switch (gainFactorEnum)
    {
    case GYRO_GAIN_FACTOR_0_5X:
        gainFactor = 0.5;
        break;
    case GYRO_GAIN_FACTOR_1X:
        gainFactor = 1.0;
        break;
    case GYRO_GAIN_FACTOR_1_5X:
        gainFactor = 1.5;
        break;
    case GYRO_GAIN_FACTOR_2X:
        gainFactor = 2;
        break;
    }

    return gainFactor;
}

// Convert from Enum Stick Pri to a Int number
uint8_t Mode_Base::stickPriToInt(gyro_stick_priority_t stickPriEnum)
{
    float stickPriNum = 100;

    switch (stickPriEnum) {
    case STICK_PRIORITY_100:
        stickPriNum = 100;
        break;
    case STICK_PRIORITY_75:
        stickPriNum = 75;
        break;
    case STICK_PRIORITY_50:
        stickPriNum = 50;
        break;
    case STICK_PRIORITY_25:
        stickPriNum = 25;
        break;
    }
    return stickPriNum; 
}


#endif