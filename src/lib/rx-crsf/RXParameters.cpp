#include "targets.h"
#if !defined(UNIT_TEST)
#include "RXEndpoint.h"
#include "FHSS.h"
#include "POWERMGNT.h"
#include "config.h"
#include "deferred.h"
#include "devServoOutput.h"
#include "helpers.h"
#include "rxtx_intf.h"
#include "logging.h"

#define RX_HAS_SERIAL1 (GPIO_PIN_SERIAL1_TX != UNDEF_PIN || OPT_HAS_SERVO_OUTPUT)
#if defined(HAS_SERIAL3)
#define RX_HAS_SERIAL2 (GPIO_PIN_SERIAL2_TX != UNDEF_PIN || OPT_HAS_SERVO_OUTPUT)
#endif

extern bool BindingModeRequest;

extern RXEndpoint crsfReceiver;

#if defined(Regulatory_Domain_EU_CE_2400)
#if defined(RADIO_LR1121) || defined(RADIO_LR2021)
char strPowerLevels[] = "10/10;25/25;25/50;25/100;25/250;25/500;25/1000;25/2000;MatchTX ";
#else
char strPowerLevels[] = "10;25;50;100;250;500;1000;2000;MatchTX ";
#endif
#else
char strPowerLevels[] = "10;25;50;100;250;500;1000;2000;MatchTX ";
#endif
static char modelString[] = "000";
// Sized for every option: luaparamMappingChannelOut() rebuilds it with the options of the selected output
static char pwmModes[] = "50Hz;60Hz;100Hz;160Hz;333Hz;400Hz;10kHzDuty;On/Off;DShot;DShot 3D;Serial RX;Serial TX;I2C SCL;I2C SDA;Serial2 RX;Serial2 TX"
#if defined(HAS_SERIAL3)
    ";Serial3 RX;Serial3 TX"
#endif
    ;

static selectionParameter luaSerialProtocol = {
    {"Protocol", CRSF_TEXT_SELECTION},
    0, // value
  "CRSF;Inverted CRSF;SBUS;Inverted SBUS;SUMD;DJI RS Pro;HoTT Telemetry;MAVLink;DisplayPort;GPS;Scorpion",
    STR_EMPTYSPACE
};

#if defined(PLATFORM_ESP32)
// eSerial1Protocol, the protocols of Serial2 and Serial3
#define SERIAL1_PROTOCOL_OPTIONS "Off;CRSF;Inverted CRSF;SBUS;Inverted SBUS;SUMD;DJI RS Pro;HoTT Telemetry;Tramp;SmartAudio;DisplayPort;GPS;Scorpion"

// Per port, built by buildSecondaryProtocolOptions()
static char serial1ProtocolOptions[sizeof(SERIAL1_PROTOCOL_OPTIONS)];

static selectionParameter luaSerial1Protocol = {
    {"Protocol2", CRSF_TEXT_SELECTION},
    0, // value
    serial1ProtocolOptions,
    STR_EMPTYSPACE
};
#endif

#if defined(HAS_SERIAL3)
static char serial2ProtocolOptions[sizeof(SERIAL1_PROTOCOL_OPTIONS)];

static selectionParameter luaSerial2Protocol = {
    {"Protocol3", CRSF_TEXT_SELECTION},
    0, // value
    serial2ProtocolOptions,
    STR_EMPTYSPACE
};
#endif

#if defined(PLATFORM_ESP32)
/**
 * @brief Build a secondary serial port's protocol options into buf (sized for SERIAL1_PROTOCOL_OPTIONS):
 * a protocol the port's pins can never run is left empty, which hides it in the Lua script while keeping
 * the indexes. The selected protocol always stays, so the user can see and change it.
 */
static void buildSecondaryProtocolOptions(char *buf, int8_t targetRxPin, int8_t targetTxPin, uint8_t selected)
{
    const char *src = SERIAL1_PROTOCOL_OPTIONS;
    char *dst = buf;
    for (uint8_t protocol = 0; *src != '\0'; protocol++)
    {
        const char *end = strchr(src, ';');
        const size_t len = end ? (size_t)(end - src) : strlen(src);
        if (protocol == selected || isSecondarySerialProtocolPossible(targetRxPin, targetTxPin, protocol))
        {
            memcpy(dst, src, len);
            dst += len;
        }
        if (!end)
            break;
        *dst++ = ';';
        src = end + 1;
    }
    *dst = '\0';
}
#endif

static selectionParameter luaSBUSFailsafeMode = {
    {"SBUS failsafe", CRSF_TEXT_SELECTION},
    0, // value
    "No Pulses;Last Pos",
    STR_EMPTYSPACE
};

static int8Parameter luaTargetSysId = {
  {"Target SysID", CRSF_UINT8},
  {
    {
      (uint8_t)1,       // value - default to 1
      (uint8_t)1,       // min
      (uint8_t)255,     // max
    }
  },
  STR_EMPTYSPACE
};
static int8Parameter luaSourceSysId = {
  {"Source SysID", CRSF_UINT8},
  {
    {
      (uint8_t)255,       // value - default to 255
      (uint8_t)1,         // min
      (uint8_t)255,       // max
    }
  },
  STR_EMPTYSPACE
};

static selectionParameter luaTlmPower = {
    {"Tlm Power", CRSF_TEXT_SELECTION},
    0, // value
    strPowerLevels,
    "mW"
};

static selectionParameter luaAntennaMode = {
    {"Antenna Mode", CRSF_TEXT_SELECTION},
    0, // value
    "Antenna 1;Antenna 2;Diversity",
    STR_EMPTYSPACE
};

static selectionParameter luaAntennaGroup = {
    {"Ant. Group", CRSF_TEXT_SELECTION},
    0, // value
    "External;Builtin",
    STR_EMPTYSPACE
};

static folderParameter luaTeamraceFolder = {
    {"Team Race", CRSF_FOLDER},
};

static selectionParameter luaTeamraceChannel = {
    {"Channel", CRSF_TEXT_SELECTION},
    0, // value
    "AUX2;AUX3;AUX4;AUX5;AUX6;AUX7;AUX8;AUX9;AUX10;AUX11;AUX12",
    STR_EMPTYSPACE
};

static selectionParameter luaTeamracePosition = {
    {"Position", CRSF_TEXT_SELECTION},
    0, // value
    "Disabled;1/Low;2;3;Mid;4;5;6/High",
    STR_EMPTYSPACE
};

//----------------------------Info-----------------------------------

static stringParameter luaModelNumber = {
    {"Model Id", CRSF_INFO},
    modelString
};

static stringParameter luaELRSversion = {
    {version_domain, CRSF_INFO},
    commit
};

//----------------------------Info-----------------------------------

//---------------------------- WiFi -----------------------------


//---------------------------- WiFi -----------------------------

//---------------------------- Output Mapping -----------------------------

static folderParameter luaMappingFolder = {
    {"Output Mapping", CRSF_FOLDER},
};

static int8Parameter luaMappingChannelOut = {
  {"Output Ch", CRSF_UINT8},
  {
    {
      (uint8_t)5,       // value - start on AUX1, value is 1-16, not zero-based
      1,                // min
      PWM_MAX_CHANNELS, // max
    }
  },
  STR_EMPTYSPACE
};

static int8Parameter luaMappingChannelIn = {
  {"Input Ch", CRSF_UINT8},
  {
    {
      0,                 // value
      1,                 // min
      CRSF_NUM_CHANNELS, // max
    }
  },
  STR_EMPTYSPACE
};

static selectionParameter luaMappingOutputMode = {
    {"Output Mode", CRSF_TEXT_SELECTION},
    0, // value
    pwmModes,
    STR_EMPTYSPACE
};

static selectionParameter luaMappingInverted = {
    {"Invert", CRSF_TEXT_SELECTION},
    0, // value
    "Off;On",
    STR_EMPTYSPACE
};

static selectionParameter luaMappingStretch = {
    {"Stretch", CRSF_TEXT_SELECTION},
    0, // value
    "Off;On",
    STR_EMPTYSPACE
};

// Option order follows eServoOutputFailsafeMode, which differs from eFailsafeMode
static selectionParameter luaMappingFailsafeMode = {
    {"Failsafe", CRSF_TEXT_SELECTION},
    0, // value
    "Set Pos;No Pulses;Last Pos",
    STR_EMPTYSPACE
};

// int16Parameter properties go to the wire as stored, so they are kept big-endian
static int16Parameter luaMappingFailsafePos = {
  {"Failsafe Pos", CRSF_UINT16},
  {
    {
      0,                             // value
      htobe16(US_CHANNEL_VALUE_MIN), // min
      htobe16(US_CHANNEL_VALUE_MAX), // max
    }
  },
  "us"
};

static commandParameter luaSetFailsafe = {
    {"Set Failsafe Pos", CRSF_COMMAND},
    lcsIdle, // step
    STR_EMPTYSPACE
};

//---------------------------- Output Mapping -----------------------------

static selectionParameter luaBindStorage = {
    {"Bind Storage", CRSF_TEXT_SELECTION},
    0, // value
    "Persistent;Volatile;Returnable;Administered",
    STR_EMPTYSPACE
};

static commandParameter luaBindMode = {
    {STR_EMPTYSPACE, CRSF_COMMAND},
    lcsIdle, // step
    STR_EMPTYSPACE
};

void RXEndpoint::loadMappingChannelFields()
{
    const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
    const rx_config_pwm_t *pwmCh = config.GetPwmChannel(ch);
    setUint8Value(&luaMappingChannelIn, pwmCh->val.inputChannel + 1);
    setTextSelectionValue(&luaMappingOutputMode, sanitizePwmOutputMode(ch, pwmCh->getMode()));
    setTextSelectionValue(&luaMappingInverted, pwmCh->val.inverted);
    setTextSelectionValue(&luaMappingStretch, pwmCh->val.stretched);
    setTextSelectionValue(&luaMappingFailsafeMode, pwmCh->val.failsafeMode);
    setUint16Value(&luaMappingFailsafePos, pwmCh->val.failsafe + US_CHANNEL_VALUE_MIN);
    LUA_FIELD_VISIBLE(luaMappingFailsafePos, pwmCh->val.failsafeMode == PWMFAILSAFE_SET_POSITION)
}

#if defined(PLATFORM_ESP32)
/**
 * @brief Append the RX and TX options of a secondary serial port (Serial2, Serial3) for output ch to pwmModes,
 * an empty option each where it is not offered. A target that defines the port's pins only offers them
 * on those pins, otherwise any output can be RX or TX, but only one output each.
 */
static void appendSecondarySerialOptions(uint8_t ch, const char *name, int8_t targetRxPin, int8_t targetTxPin,
                                         eServoOutputMode rxMode, eServoOutputMode txMode)
{
    bool offerRx = false;
    bool offerTx = false;
    if (targetRxPin != UNDEF_PIN || targetTxPin != UNDEF_PIN)
    {
        offerRx = GPIO_PIN_PWM_OUTPUTS[ch] == targetRxPin;
        offerTx = GPIO_PIN_PWM_OUTPUTS[ch] == targetTxPin;
    }
    else if (!isPrimarySerialPin(GPIO_PIN_PWM_OUTPUTS[ch]))
    {
        // otherwise allow any pin the primary Serial doesn't always use to be either RX or TX but only once
        offerRx = true;
        offerTx = true;
        for (uint8_t other = 0; other < GPIO_PIN_PWM_OUTPUTS_COUNT; other++)
        {
            if (other == ch)
                continue;
            const eServoOutputMode mode = config.GetPwmChannel(other)->getMode();
            if (mode == rxMode)
                offerRx = false;
            if (mode == txMode)
                offerTx = false;
        }
    }
    // Output-only pins can transmit but not receive
    if (OPT_PWM_OUT_ONLY)
    {
        offerRx = false;
    }

    strcat(pwmModes, ";");
    if (offerRx)
    {
        strcat(pwmModes, name);
        strcat(pwmModes, " RX");
    }
    strcat(pwmModes, ";");
    if (offerTx)
    {
        strcat(pwmModes, name);
        strcat(pwmModes, " TX");
    }
}
#endif

void RXEndpoint::luaparamMappingChannelOut(propertiesCommon *item, uint8_t arg)
{
    // arg is 1-based and indexes GPIO_PIN_PWM_OUTPUTS, which may have fewer than PWM_MAX_CHANNELS entries
    arg = constrain(arg, 1, GPIO_PIN_PWM_OUTPUTS_COUNT);

    bool sclAssigned = false;
    bool sdaAssigned = false;

    const char *no1Option    = ";";
    const char *no2Options   = ";;";
    const char *serial_RX    = ";Serial RX";
    const char *serial_TX    = ";Serial TX";
    const char *i2c_SCL      = ";I2C SCL;";
    const char *i2c_SDA      = ";;I2C SDA";
    const char *i2c_BOTH     = ";I2C SCL;I2C SDA";
#if defined(PLATFORM_ESP32)
    const char *dshot        = ";DShot;DShot 3D";
#endif

    const char *pModeString;


    // find out if use once only modes have already been assigned
    for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ch++)
    {
      if (ch == (arg -1))
        continue;

      eServoOutputMode mode = config.GetPwmChannel(ch)->getMode();

      if (mode == somSCL)
        sclAssigned = true;

      if (mode == somSDA)
        sdaAssigned = true;
    }

    setUint8Value(&luaMappingChannelOut, arg);

    // When the selected output channel changes, update the available PWM modes for that pin
    // Truncate the select options before the ; following On/Off
    pwmModes[50] = '\0';

#if defined(PLATFORM_ESP32)
    // DShot output (2 options)
    // ;DShot;DShot3D
    if (GPIO_PIN_PWM_OUTPUTS[arg-1] != 0)   // DShot doesn't work with GPIO0, exclude it
    {
        pModeString = dshot;
    }
    else
#endif
    {
        pModeString = no2Options;
    }
    strcat(pwmModes, pModeString);

    // SerialIO outputs (1 option)
    // ;[Serial RX] | [Serial TX]
    if (!OPT_PWM_OUT_ONLY && GPIO_PIN_PWM_OUTPUTS[arg-1] == U0RXD_GPIO_NUM)
    {
        pModeString = serial_RX;
    }
    else if (GPIO_PIN_PWM_OUTPUTS[arg-1] == U0TXD_GPIO_NUM) // transmits, so also on output-only pins
    {
        pModeString = serial_TX;
    }
    else
    {
        pModeString = no1Option;
    }
    strcat(pwmModes, pModeString);

    // I2C pins (2 options)
    // ;[I2C SCL] ;[I2C SDA]
    if (!OPT_PWM_OUT_ONLY && (GPIO_PIN_SCL != UNDEF_PIN || GPIO_PIN_SDA != UNDEF_PIN))
    {
        // If the target defines SCL/SDA then those pins MUST be used
        if (GPIO_PIN_PWM_OUTPUTS[arg-1] == GPIO_PIN_SCL)
        {
            pModeString = i2c_SCL;
        }
        else if (GPIO_PIN_PWM_OUTPUTS[arg-1] == GPIO_PIN_SDA)
        {
            pModeString = i2c_SDA;
        }
        else
        {
            pModeString = no2Options;
        }
    }
    else if (!OPT_PWM_OUT_ONLY)
    {
        // otherwise allow any pin to be either SCL or SDA but only once
        if (sclAssigned && !sdaAssigned)
        {
            pModeString = i2c_SDA;
        }
        else if (sdaAssigned && !sclAssigned)
        {
            pModeString = i2c_SCL;
        }
        else if (!sclAssigned && !sdaAssigned)
        {
            pModeString = i2c_BOTH;
        }
        else
        {
            pModeString = no2Options;
        }
    }
    else
    {
        pModeString = no2Options;
    }
    strcat(pwmModes, pModeString);

    // nothing to do for unsupported somPwm mode
    strcat(pwmModes, no1Option);

#if defined(PLATFORM_ESP32)
    appendSecondarySerialOptions(arg - 1, "Serial2", GPIO_PIN_SERIAL1_RX, GPIO_PIN_SERIAL1_TX, somSerial1RX, somSerial1TX);
#if defined(HAS_SERIAL3)
    appendSecondarySerialOptions(arg - 1, "Serial3", GPIO_PIN_SERIAL2_RX, GPIO_PIN_SERIAL2_TX, somSerial2RX, somSerial2TX);
#endif
#endif

    // trim off trailing semicolons (assumes pwmModes has at least 1 non-semicolon)
    for (auto lastPos = strlen(pwmModes)-1; pwmModes[lastPos] == ';'; lastPos--)
    {
        pwmModes[lastPos] = '\0';
    }

    // update the related fields to represent the selected channel
    loadMappingChannelFields();
}

static void luaparamMappingChannelIn(propertiesCommon *item, uint8_t arg)
{
  const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
  rx_config_pwm_t newPwmCh;
  newPwmCh.raw = config.GetPwmChannel(ch)->raw;
  newPwmCh.val.inputChannel = arg - 1; // convert 1-16 -> 0-15

  config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

static void luaparamMappingOutputMode(propertiesCommon *item, uint8_t arg)
{
  UNUSED(item);
  const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
  rx_config_pwm_t newPwmCh;
  newPwmCh.raw = config.GetPwmChannel(ch)->raw;
  newPwmCh.setMode(sanitizePwmOutputMode(ch, arg));
  config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

static void luaparamMappingInverted(propertiesCommon *item, uint8_t arg)
{
  UNUSED(item);
  const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
  rx_config_pwm_t newPwmCh;
  newPwmCh.raw = config.GetPwmChannel(ch)->raw;
  newPwmCh.val.inverted = arg;

  config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

static void luaparamMappingStretch(propertiesCommon *item, uint8_t arg)
{
  UNUSED(item);
  const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
  rx_config_pwm_t newPwmCh;
  newPwmCh.raw = config.GetPwmChannel(ch)->raw;
  newPwmCh.val.stretched = arg;

  config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

static void luaparamMappingFailsafeMode(propertiesCommon *item, uint8_t arg)
{
  UNUSED(item);
  if (arg > PWMFAILSAFE_LAST_POSITION)
  {
    return;
  }
  const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
  rx_config_pwm_t newPwmCh;
  newPwmCh.raw = config.GetPwmChannel(ch)->raw;
  newPwmCh.val.failsafeMode = arg;

  config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

static void luaparamMappingFailsafePos(propertiesCommon *item, int32_t arg)
{
  UNUSED(item);
  const uint8_t ch = luaMappingChannelOut.properties.u.value - 1;
  rx_config_pwm_t newPwmCh;
  newPwmCh.raw = config.GetPwmChannel(ch)->raw;
  newPwmCh.val.failsafe = constrain(arg, US_CHANNEL_VALUE_MIN, US_CHANNEL_VALUE_MAX) - US_CHANNEL_VALUE_MIN;

  config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

void RXEndpoint::luaparamSetFailsafe(propertiesCommon *item, uint8_t arg)
{
  commandStep_e newStep;
  const char *msg;
  if (arg == lcsClick)
  {
    newStep = lcsAskConfirm;
    msg = "Set failsafe to curr?";
  }
  else if (arg == lcsConfirmed)
  {
    // This is generally not seen by the user, since we'll disconnect to commit config
    // and the handset will send another lcdQuery that will overwrite it with idle
    newStep = lcsExecuting;
    msg = "Setting failsafe";
    servoCurrentToFailsafeConfig();
  }
  else
  {
    newStep = lcsIdle;
    msg = STR_EMPTYSPACE;
  }

  sendCommandResponse((commandParameter *)item, newStep, msg);
}

static void luaparamSetPower(propertiesCommon* item, uint8_t arg)
{
  UNUSED(item);
  uint8_t newPower = arg + POWERMGNT::getMinPower();
  if (newPower > POWERMGNT::getMaxPower())
  {
    newPower = PWR_MATCH_TX;
  }

  config.SetPower(newPower);
  // POWERMGNT::setPower() will be called in updatePower() in the main loop
}

void RXEndpoint::registerParameters()
{
  registerParameter(&luaSerialProtocol, [](propertiesCommon* item, uint8_t arg){
    config.SetSerialProtocol((eSerialProtocol)arg);
  });

#if defined(PLATFORM_ESP32)
  if (RX_HAS_SERIAL1)
  {
    registerParameter(&luaSerial1Protocol, [](propertiesCommon* item, uint8_t arg){
      config.SetSerial1Protocol((eSerial1Protocol)arg);
    });
  }
#endif
#if defined(HAS_SERIAL3)
  if (RX_HAS_SERIAL2)
  {
    registerParameter(&luaSerial2Protocol, [](propertiesCommon* item, uint8_t arg){
      config.SetSerial2Protocol((eSerial1Protocol)arg);
    });
  }
#endif

  registerParameter(&luaSBUSFailsafeMode, [](propertiesCommon* item, uint8_t arg){
    config.SetFailsafeMode((eFailsafeMode)arg);
  });

  registerParameter(&luaTargetSysId, [](propertiesCommon* item, uint8_t arg){
    config.SetTargetSysId((uint8_t)arg);
  });
  registerParameter(&luaSourceSysId, [](propertiesCommon* item, uint8_t arg){
    config.SetSourceSysId((uint8_t)arg);
  });

  if (GPIO_PIN_ANT_CTRL != UNDEF_PIN)
  {
    registerParameter(&luaAntennaMode, [](propertiesCommon* item, uint8_t arg){
      config.SetAntennaMode(arg);
    });
  }

  if (GPIO_PIN_ANT_GROUP != UNDEF_PIN)
  {
    registerParameter(&luaAntennaGroup, [](propertiesCommon* item, uint8_t arg){
      config.SetAntennaGroup(arg);
    });
  }

  if (POWERMGNT::getMinPower() != POWERMGNT::getMaxPower())
  {
    filterOptions(&luaTlmPower, POWERMGNT::getMinPower(), POWERMGNT::getMaxPower(), strPowerLevels);
    strcat(strPowerLevels, ";MatchTX ");
    registerParameter(&luaTlmPower, &luaparamSetPower);
  }

  // Teamrace
  registerParameter(&luaTeamraceFolder);
  registerParameter(&luaTeamraceChannel, [](propertiesCommon* item, uint8_t arg) {
    config.SetTeamraceChannel(arg + AUX2);
  }, luaTeamraceFolder.common.id);
  registerParameter(&luaTeamracePosition, [](propertiesCommon* item, uint8_t arg) {
    config.SetTeamracePosition(arg);
  }, luaTeamraceFolder.common.id);

  if (OPT_HAS_SERVO_OUTPUT)
  {
    luaMappingChannelOut.properties.u.max = std::min<int>(GPIO_PIN_PWM_OUTPUTS_COUNT, PWM_MAX_CHANNELS);
    luaparamMappingChannelOut(&luaMappingOutputMode.common, luaMappingChannelOut.properties.u.value);
    registerParameter(&luaMappingFolder);
    registerParameter(&luaMappingChannelOut, [&](propertiesCommon* item, uint8_t arg) {
        luaparamMappingChannelOut(item, arg);
    }, luaMappingFolder.common.id);
    registerParameter(&luaMappingChannelIn, &luaparamMappingChannelIn, luaMappingFolder.common.id);
    registerParameter(&luaMappingOutputMode, &luaparamMappingOutputMode, luaMappingFolder.common.id);
    registerParameter(&luaMappingInverted, &luaparamMappingInverted, luaMappingFolder.common.id);
    registerParameter(&luaMappingStretch, &luaparamMappingStretch, luaMappingFolder.common.id);
    registerParameter(&luaMappingFailsafeMode, &luaparamMappingFailsafeMode, luaMappingFolder.common.id);
    registerParameter(&luaMappingFailsafePos, &luaparamMappingFailsafePos, luaMappingFolder.common.id);
    registerParameter(&luaSetFailsafe, [&](propertiesCommon* item, uint8_t arg) {
        luaparamSetFailsafe(item, arg);
    });
  }

  registerParameter(&luaBindStorage, [](propertiesCommon* item, uint8_t arg) {
    config.SetBindStorage((rx_config_bindstorage_t)arg);
  });
  registerParameter(&luaBindMode, [this](propertiesCommon* item, uint8_t arg){
    // Complete when TX polls for status i.e. going back to idle, because we're going to lose connection
    if (arg == lcsQuery) {
      deferExecutionMillis(200, EnterBindingModeSafely);
    }
    sendCommandResponse(&luaBindMode, arg < 5 ? lcsExecuting : lcsIdle, arg < 5 ? "Entering..." : "");
  });

  registerParameter(&luaModelNumber);
  registerParameter(&luaELRSversion);
}

static void updateBindModeLabel()
{
  if (config.IsOnLoan())
    luaBindMode.common.name = "Return Model";
  else
    luaBindMode.common.name = "Enter Bind Mode";
}

void RXEndpoint::updateParameters()
{
  setTextSelectionValue(&luaSerialProtocol, config.GetSerialProtocol());
#if defined(PLATFORM_ESP32)
  if (RX_HAS_SERIAL1)
  {
    buildSecondaryProtocolOptions(serial1ProtocolOptions, GPIO_PIN_SERIAL1_RX, GPIO_PIN_SERIAL1_TX, config.GetSerial1Protocol());
    setTextSelectionValue(&luaSerial1Protocol, config.GetSerial1Protocol());
  }
#endif
#if defined(HAS_SERIAL3)
  if (RX_HAS_SERIAL2)
  {
    buildSecondaryProtocolOptions(serial2ProtocolOptions, GPIO_PIN_SERIAL2_RX, GPIO_PIN_SERIAL2_TX, config.GetSerial2Protocol());
    setTextSelectionValue(&luaSerial2Protocol, config.GetSerial2Protocol());
  }
#endif

  setTextSelectionValue(&luaSBUSFailsafeMode, config.GetFailsafeMode());

  if (GPIO_PIN_ANT_CTRL != UNDEF_PIN)
  {
    setTextSelectionValue(&luaAntennaMode, config.GetAntennaMode());
  }

  if (GPIO_PIN_ANT_GROUP != UNDEF_PIN)
  {
    setTextSelectionValue(&luaAntennaGroup, config.GetAntennaGroup());
  }

  if (MinPower != MaxPower)
  {
    // The last item (for MatchTX) will be MaxPower - MinPower + 1
    uint8_t luaPwrVal = (config.GetPower() == PWR_MATCH_TX) ? POWERMGNT::getMaxPower() + 1 : config.GetPower();
    setTextSelectionValue(&luaTlmPower, luaPwrVal - POWERMGNT::getMinPower());
  }

  // Teamrace
  setTextSelectionValue(&luaTeamraceChannel, config.GetTeamraceChannel() - AUX2);
  setTextSelectionValue(&luaTeamracePosition, config.GetTeamracePosition());

  if (OPT_HAS_SERVO_OUTPUT)
  {
    loadMappingChannelFields();
  }

  if (config.GetModelId() == 255)
  {
    setStringValue(&luaModelNumber, "Off");
  }
  else
  {
    itoa(config.GetModelId(), modelString, 10);
    setStringValue(&luaModelNumber, modelString);
  }
  setTextSelectionValue(&luaBindStorage, config.GetBindStorage());
  updateBindModeLabel();

  if (config.GetSerialProtocol() == PROTOCOL_MAVLINK)
  {
    setUint8Value(&luaSourceSysId, config.GetSourceSysId() == 0 ? 255 : config.GetSourceSysId());  //display Source sysID if 0 display 255 to mimic logic in SerialMavlink.cpp
    setUint8Value(&luaTargetSysId, config.GetTargetSysId() == 0 ? 1 : config.GetTargetSysId());  //display Target sysID if 0 display 1 to mimic logic in SerialMavlink.cpp
    LUA_FIELD_SHOW(luaSourceSysId)
    LUA_FIELD_SHOW(luaTargetSysId)
  }
  else
  {
    LUA_FIELD_HIDE(luaSourceSysId)
    LUA_FIELD_HIDE(luaTargetSysId)
  }
}
#endif
