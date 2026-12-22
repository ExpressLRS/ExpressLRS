# USB Joystick Main Objective Implementation Plan

## Scope

Implement native USB HID joystick support for ESP32-S3 receivers using the built-in OTG USB interface.

This plan covers only the main objective:

- Map incoming CRSF channels 1-8 to eight USB joystick axes.
- Map incoming CRSF channels 9-16 to eight USB joystick buttons.
- Retain the last valid USB HID report when the radio link disconnects.
- Keep the feature limited to `esp32s3-rx.ini` receiver targets.

Web configuration and transmitter-side configuration are deferred to later phases.

## Required Mapping

Use the standard 16-channel CRSF channel array in `ChannelData`:

| CRSF channel | USB output |
| --- | --- |
| CH1 | X axis |
| CH2 | Y axis |
| CH3 | Z axis |
| CH4 | Rx axis |
| CH5 | Ry axis |
| CH6 | Rz axis |
| CH7 | Slider axis |
| CH8 | Dial axis |
| CH9 | Button 1 |
| CH10 | Button 2 |
| CH11 | Button 3 |
| CH12 | Button 4 |
| CH13 | Button 5 |
| CH14 | Button 6 |
| CH15 | Button 7 |
| CH16 | Button 8 |

Axis values must be constrained to the standard CRSF channel range and linearly mapped to the selected HID axis range. Buttons are pressed when their source channel is at least `CRSF_CHANNEL_VALUE_2000`; otherwise they are released.

## USB and Hardware Constraints

- Native USB is separate from the UART `Serial` used for the receiver serial protocol.
- S3 receiver debug logging currently uses `USBSerial` when USB JTAG is not enabled.
- The implementation must preserve USB CDC where it is currently expected, using a composite HID + CDC device if supported by the pinned Arduino-ESP32 USB stack.
- S3 receiver passthrough or diagnostic USB use must not be broken by HID enumeration.
- Builds with `ESP32_S3_USB_JTAG_ENABLED` must explicitly remain incompatible with or suppress USB joystick HID, because both features claim the native USB interface.
- USB HID reports must not be generated from the radio timer interrupt. USB stack calls may lock or block.

## Implementation Architecture

### 1. Build Configuration

Update the common ESP32-S3 receiver environment in `src/targets/esp32s3-rx.ini` to:

- Enable `ARDUINO_USB_MODE`, matching the S3 transmitter and C3 receiver target definitions.
- Add the dedicated `USE_USB_JOYSTICK` capability define so only S3 receivers compile the feature.
- Keep `USE_USB_JOYSTICK` scoped to the S3 RX common environment so SX128X, SX127X, LR1121, and LR2021 S3 variants all receive it.

Before implementing the full device, make a small compile probe against the pinned Arduino-ESP32 version to verify that USB HID and CDC can be instantiated together.

### 2. Reuse Existing Joystick Code Where Appropriate

The configurable USB joystick used with EdgeTX is implemented by EdgeTX, not by ExpressLRS. EdgeTX source is not present in this repository, so there is no local EdgeTX HID descriptor or joystick implementation to reuse directly. If compatibility with an EdgeTX-supported mapping or report layout is desired, inspect the specific EdgeTX implementation as a separate external reference before fixing the RX descriptor.

The current ELRS tree still provides related channel-mapping references:

- `src/lib/BLE/devBLE.cpp` is the strongest in-repository mapping reference. It already maps CH1-8 to eight axes, CH9-16 to eight buttons, and uses a high-position button threshold. Extract or reproduce its mapping semantics into a transport-independent helper, but do not reuse `BleGamepad` or its callback directly because that implementation is TX-only and writes through BLE immediately from the handset callback.
- `src/lib/WIFI/wifiJoystick.cpp` is reusable as a range-conversion and frame-generation reference. Its input clamp and CRSF-to-unsigned mapping are applicable to the HID report, but its UDP transport and TX-only lifecycle are not.
- `src/lib/tx-crsf/TXUSBConnector.cpp` is serial CRSF over `TxUSB`, not a USB HID joystick. Its USB CDC routing and connector behavior must not be used as the joystick transport.

Introduce a small platform-independent `JoystickMapper` or equivalent helper for CRSF channel-to-report conversion. Keep HID registration and report transmission in the S3 RX USB device. This permits reuse of ELRS mapping conventions without pretending the ELRS TX USB serial code provides a joystick implementation. Any EdgeTX HID descriptor code, if adopted, must be evaluated separately for licensing and API compatibility.

### 3. USB Joystick Library

Add an S3-RX-only library, for example `src/lib/USB/` or `src/lib/USBJoystick/`, consistent with the existing device library layout.

Suggested public files:

- `USBJoystick.h`
- `USBJoystick.cpp`
- `devUSBJoystick.h`
- `devUSBJoystick.cpp`

Responsibilities:

- Build and register the fixed HID joystick descriptor with eight axes and eight buttons.
- Initialize the native USB HID interface with a stable ELRS product/manufacturer identity.
- Maintain the most recent valid HID report.
- Convert a supplied 16-channel snapshot into a HID report.
- Submit reports from normal task/device execution rather than timer ISR context.
- Avoid sending before the USB host has successfully initialized or mounted where the Arduino API can report that state.

The HID mapper should be separate from USB transport calls so its range conversion and button behavior can be unit-tested without hardware.

### 4. Frame-Driven Receiver Integration

The receiver already marks completed RC frames through `crsfRCFrameAvailable()` in `src/src/rx-serial/devSerialIO.cpp`.

Add a USB joystick frame notification that:

- Is set only when a complete, model-matched RC frame is accepted.
- Uses a small interrupt-safe or atomic pending flag.
- Does not overwrite the last valid report merely because the link has become disconnected.

Add `USB_Joystick_device` to the receiver device affinity list in `src/src/rx_main.cpp` under the S3 capability guard. Run it on the normal receiver loop core, not the radio timer core.

The device timeout should:

1. Check whether a complete new frame is pending.
2. Atomically consume the pending flag.
3. Snapshot all 16 `ChannelData` values with interrupts briefly disabled, following the existing serial device pattern.
4. Reject stale or incomplete snapshots.
5. Generate and retain a new HID report.
6. Send the report when USB is ready.

The device scheduler can return a short timeout while active. The implementation must avoid a high-frequency busy loop when no frame is pending.

### 5. Model Match and Team Race Behavior

HID output must follow receiver output eligibility rather than exposing OTA channel data unconditionally.

- Do not update the HID report when `connectionHasModelMatch` is false.
- Respect `teamraceHasModelMatch` consistently with the existing serial and servo output paths.
- If an eligible frame has not been received, preserve the previous report unchanged.

### 6. Disconnect Behavior

On radio disconnect, tentative connection, or channel-data reset:

- Do not center axes.
- Do not release buttons.
- Do not construct a report from unset channel values.
- Continue retaining the last successfully generated valid report in memory.

On USB reconnect, the device may send the retained report to initialize the host. It must not wait for a new radio packet before restoring the joystick state.

## Focused Unit Tests

Add host-side tests for the HID mapper and value conversion:

- Standard CRSF minimum maps to the HID minimum.
- Standard CRSF center maps to the HID center.
- Standard CRSF maximum maps to the HID maximum.
- Extended values outside the standard range are clamped before conversion.
- `CRSF_CHANNEL_VALUE_UNSET` is rejected rather than converted.
- Channels 1-8 populate the required axes.
- Channels 9-16 populate buttons 1-8 in order.
- A button below the high threshold is released.
- A button at or above `CRSF_CHANNEL_VALUE_2000` is pressed.
- A rejected or incomplete frame leaves the previous report unchanged.

Keep USB stack calls outside these tests.

## Build Validation

Run firmware builds for every S3 RX radio family:

- SX128X 2.4 GHz
- SX127X 900 MHz
- LR1121
- LR2021

For each family, verify:

- The `USBJoystick` code is compiled only for S3 RX.
- CDC and HID initialize together.
- The existing native `USBSerial` references still compile.
- No duplicate USB initialization or descriptor ownership exists.
- Flash and RAM usage remain acceptable.

Also run the repository's native unit test suite and the existing frontend checks to confirm the feature has not affected unrelated sources or generated web assets.

## Hardware Validation

Physical testing is currently unavailable, so record these as required release validation items:

1. The receiver enumerates as an ELRS USB joystick on Windows and Linux.
2. A CDC serial interface remains available when CDC is enabled.
3. All eight axes move independently with CH1-CH8.
4. Buttons 1-8 reflect CH9-CH16 high/low states.
5. Moving the inputs at the configured packet rate does not stall the radio loop.
6. Disconnecting RF leaves every axis and button at its last valid position.
7. Reconnecting the USB cable restores the last valid report.
8. Rebooting, entering bootloader mode, and existing UART/passthrough workflows remain functional.
9. USB JTAG-enabled builds do not initialize the joystick device or introduce descriptor conflicts.

## Risks and Decisions

- The pinned Arduino-ESP32 version must support composite HID + CDC on ESP32-S3.
- Arduino's predefined gamepad descriptor may not expose exactly the desired eight named axes. A custom HID descriptor may be required to guarantee X, Y, Z, Rx, Ry, Rz, Slider, and Dial.
- USB report writes must remain outside the radio timer ISR to avoid latency and locking problems.
- A stable VID/PID and product identity must be selected before release, including ownership and USB-IF implications.
- `USBSerial` debug and passthrough behavior must be tested against composite mode before release.

## Completion Criteria

The main objective is complete when an ESP32-S3 ELRS receiver:

- Builds with native USB HID support across all S3 RX target variants.
- Enumerates with eight axes and eight buttons.
- Maps CH1-8 and CH9-16 according to the table above.
- Emits valid reports from complete, eligible radio frames.
- Preserves the last valid report across RF disconnects.
- Does not move USB work into the radio timer interrupt.
- Preserves existing UART, CDC, update, and USB JTAG conflict behavior.

## Validation Policy

For quick iterative changes, compile only `Unified_ESP32S3_2400_RX_via_UART`. It exercises the complete S3 RX USB joystick path without rebuilding every radio implementation. Run the complete S3 RX matrix only after implementation is stable or before final validation.

## Implementation Status

Implemented:

- `USE_USB_JOYSTICK` is enabled for the common ESP32-S3 RX target configuration.
- Native TinyUSB HID exposes the required eight 16-bit axes and eight buttons.
- Native TinyUSB CDC is used alongside HID so the OTG PHY is owned by one composite stack; S3 debug logging is routed to that CDC stream.
- CRSF CH1-8 map to X, Y, Z, Rx, Ry, Rz, Slider, and Dial.
- CRSF CH9-16 map to buttons 1-8 with the inclusive `CRSF_CHANNEL_VALUE_2000` threshold.
- Complete eligible frames are processed on the receiver loop core at a 1 ms device cadence.
- Disconnected, stale, incomplete, or model-mismatched frames leave the last valid HID report unchanged.
- USB-JTAG-enabled builds suppress the joystick device and retain the original footprint.
- `USBJoystick` is excluded from dependency discovery on non-S3 RX targets.
- Host-side mapper unit tests were added.

Validation completed:

- All ESP32-S3 RX radio families build: SX128X, SX127X, LR1121, and LR2021.
- ESP32-C3 RX and the ESP32-S3 USB-JTAG suppression configuration build successfully.
- The standard S3 2.4 GHz build uses 24.9% RAM and 60.8% flash in the available bare configuration.

Validation still required:

- Host-side tests could not execute because the Windows environment does not provide the native GCC/G++ toolchain expected by PlatformIO. The mapper is compiled by every S3 firmware build.
- USB enumeration, axis/button behavior, report latency, USB reconnect, CDC operation, and bootloader/update behavior require physical hardware.
