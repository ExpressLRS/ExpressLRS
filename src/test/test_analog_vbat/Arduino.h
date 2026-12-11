#pragma once

// Stand-in for the Arduino core in native builds: devAnalogVbat.cpp includes
// <Arduino.h>, but everything it uses (millis etc.) comes from native.h via
// targets.h, and analogRead is stubbed in the test itself.
#include "targets.h"
