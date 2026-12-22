# USB Joystick Web Configuration Plan

## Scope

Implement the side objective in `USB-JOYSTICK.md`: configure the ESP32-S3 receiver USB joystick mapping through the ELRS receiver web UI.

This plan depends on the main-objective `USE_USB_JOYSTICK` implementation and covers:

- One mapping row per CRSF input channel, CH1-CH16.
- Mapping type `Axis`, `Button`, or `None` for every input channel.
- Axis selection and inversion.
- Multi-position button mappings.
- Persistent RX configuration.
- Boot-time HID descriptor generation containing only used axes and buttons.
- Web configuration JSON, validation, UI, and migration.

The user is expected to unplug and reconnect the receiver when a mapping change modifies the USB descriptor. Transmitter-side configuration remains a stretch objective and is outside this document.

## Current Foundation

The main-objective implementation already provides:

- A fixed CRSF-to-HID mapper in `src/lib/USBJoystick/JoystickMapper.*`.
- A custom HID descriptor in `src/lib/USBJoystick/devUSBJoystick.cpp`.
- A 17-byte report containing eight 16-bit axes and one 8-button byte.
- A loop-core device that retains the last valid report on disconnect.

Web-configurable multi-position buttons require changing that fixed mapper and descriptor. Mapping configuration must therefore be designed as a runtime input to the mapper rather than added only to the web layer.

## Mapping Rules

### Per Input Channel

Each CRSF channel has one mapping record:

- `None`: the channel produces no joystick input.
- `Axis`: the channel drives one selected USB axis.
- `Button`: the channel selects exactly one active USB button from a contiguous set allocated for that channel.

### Axis Mapping

Axis choices are:

1. X
2. Y
3. Z
4. Rx
5. Ry
6. Rz
7. Slider
8. Dial

An axis mapping optionally inverts the source channel before conversion.

Each HID axis must have at most one source channel. The backend must reject a mapping containing duplicate axis assignments rather than relying on row order to choose a winner. The web UI should disable already-used axes in other rows where practical.

Axes without a source are omitted entirely from the HID descriptor and report. Once valid reports are produced, disconnect continues to retain the last good complete report as required by the main objective.

### Button Mapping

A channel configured as a button mapping has a position count from 1 through 8, defaulting to 1.

Button positions are allocated deterministically in CH1-to-CH16 order. For each button-mapped channel, positions are assigned consecutively starting at the next available button number.

Example:

- CH2: Button, 3 positions => buttons 1-3
- CH5: Button, 1 position => button 4
- CH9: Button, 2 positions => buttons 5-6

For a one-position mapping, the output is a conventional binary button: released below `CRSF_CHANNEL_VALUE_2000` and pressed at or above that threshold. This preserves the main objective's default CH9-CH16 behavior.

For mappings with two or more positions, exactly one button is active for a valid channel and the CRSF standard range is divided into equal bins. For source value $v$, position count $N$, minimum $v_{min}$, and maximum $v_{max}$:

$$
position = \min\left(\left\lfloor\frac{(clamp(v, v_{min}, v_{max}) - v_{min})N}{v_{max} - v_{min} + 1}\right\rfloor, N - 1\right)
$$

For a 3-position mapping, this produces low, middle, and high ranges. Values below the standard minimum clamp to the first position; values above the standard maximum clamp to the last position.

### Button Capacity

Expose only the buttons allocated by active mappings.

Constraints:

- Maximum positions per source channel: 8.
- Maximum total allocated buttons: 32.
- A configuration exceeding either limit is rejected in full and no partial mapping is saved.
- The web UI displays the calculated button count and disables Save when it exceeds 32.

The boot-time descriptor advertises exactly `axisCount` axis usages and `buttonCount` buttons. Padding may add report bytes when the button count is not byte-aligned, but unused button usages must not be advertised. The report-layout object must include axis count, button count, button byte count, axis source indexes, and button position ranges derived from the persisted mappings.

## Persistence Model

Define a compact mapping type in `src/lib/CONFIG/config.h`:

```cpp
typedef enum : uint8_t {
    USB_JOYSTICK_MAPPING_NONE,
    USB_JOYSTICK_MAPPING_AXIS,
    USB_JOYSTICK_MAPPING_BUTTON,
} usb_joystick_mapping_type_t;

typedef union {
    struct {
        uint16_t type:2,
                 axis:3,
                 inverted:1,
                 positions:3,
                 unused:7;
    } val;
    uint16_t raw;
} rx_config_usb_joystick_t;
```

Store 16 records in `rx_config_t`:

```cpp
rx_config_usb_joystick_t usbJoystick[CRSF_NUM_CHANNELS];
```

Store `positions` as the actual count minus one so values 0-7 represent 1-8 positions. The web JSON layer may send the raw 16-bit record, matching the existing PWM configuration convention.

### Defaults

Apply the main-objective static mapping as the default:

- CH1-CH8: Axis mappings to X, Y, Z, Rx, Ry, Rz, Slider, Dial.
- CH9-CH16: Button mappings with one position each.
- Inversion disabled.

This preserves current behavior for receivers upgraded from configuration version 11 and for factory-reset devices.

### Config Version Migration

1. Increase `RX_CONFIG_VERSION` from 11 to 12.
2. Preserve the current version-11 `rx_config_t` layout as `v11_rx_config_t` in `config_legacy.h`.
3. Add `UpgradeEepromV11()`.
4. Copy all existing fields from v11, including PWM raw values and receiver IDs.
5. Initialize `usbJoystick` from the default static mapping.
6. Commit the version-12 structure once migration succeeds.
7. Add compile-time size/layout assertions for the mapping record and resulting configuration change.
8. Verify a reboot restores the identical persisted mapping and descriptor layout.

The migration path must not bind or reset the receiver when only the added joystick fields are introduced.

### RxConfig API

Add focused methods:

- `GetUSBJoystickChannel(uint8_t channel)`
- `SetUSBJoystickChannel(uint8_t channel, uint16_t raw)`

Setters must ignore out-of-range channel indexes and mark `EVENT_CONFIG_MODEL_CHANGED` or a dedicated joystick config event when the stored value changes. A dedicated `EVENT_CONFIG_USB_JOYSTICK_CHANGED` is preferable if configuration is made live without reboot.

Runtime validation should use decoded records rather than trusting raw fields from JSON.

## Mapper Changes

Refactor `src/lib/USBJoystick/JoystickMapper.*` so mapping and the boot-time descriptor-derived layout are explicit inputs. Replace the fixed `report_t` payload with a bounded report buffer and layout object:

```cpp
struct usb_joystick_layout_t {
    uint8_t axisCount;
    uint8_t buttonCount;
    uint8_t reportLength;
    uint8_t axisChannel[8];
    uint8_t buttonChannel[32];
    uint8_t buttonPosition[32];
};

bool mapChannels(
    const uint32_t channels[CRSF_NUM_CHANNELS],
    const rx_config_usb_joystick_t mappings[CRSF_NUM_CHANNELS],
    const usb_joystick_layout_t &layout,
    uint8_t *report,
    size_t reportLength);
```

The concrete representation may be compressed further, but the layout must encode only advertised outputs and map each output back to its source channel. The complete HID report, excluding the report ID, must remain within the 64-byte endpoint limit.

Responsibilities:

- Clamp source values to the standard CRSF channel range.
- Convert axis channels to the signed 16-bit HID range.
- Invert axis values without signed overflow.
- Populate only the axis usages present in the boot-time descriptor, in the descriptor's canonical order.
- Clear all advertised button bits before evaluating mappings.
- Calculate button-base indexes in channel order.
- Activate one button for every valid button-mapped channel.
- Reject invalid mapping types, position counts, duplicate axes, or more than 32 allocated buttons.
- Preserve the existing report if the channel snapshot or mapping is invalid.

Add a separate `validateMappings()` helper usable by the web backend, runtime mapper, and unit tests. The mapper must not rely on the web UI to enforce invariants.

The USB device must build and register its descriptor only once during startup from a validated persisted mapping. It should snapshot the resulting report layout and mapping records so runtime report generation cannot consult partially changed configuration. After Save and reboot, the user must unplug/replug the USB cable or otherwise trigger host re-enumeration so the new descriptor is loaded.

Add a descriptor builder that emits HID items for only the enabled axes and allocated buttons. Axis ordering remains X, Y, Z, Rx, Ry, Rz, Slider, Dial; omitted axes are skipped in the report item and report payload. Button fields use the next byte-aligned count sufficient for the allocated buttons, with no extra usages in the descriptor. Reuse the existing Arduino-ESP32 `USBHID` report-ID infrastructure, but replace the fixed descriptor with a bounded heap/RAM buffer assembled before `USB.begin()` and retained for the lifetime of the device.

If there are no mapped axes or buttons, reject that mapping so the receiver cannot enumerate an empty joystick. The descriptor builder and report mapper must assert that the descriptor declares exactly the same output counts represented by the report layout.

## Web API

Only expose joystick settings on receivers compiled with `USE_USB_JOYSTICK`.

### GET `/config`

Add capability metadata:

```json
"settings": {
  "has_usb_joystick": true,
  "usb_joystick_axis_count": 8,
  "usb_joystick_button_count": 32,
  "usb_joystick_max_positions": 8
}
```

Add a mapping array:

```json
"config": {
  "usb-joystick": [
    0,
    0,
    0
  ]
}
```

Each entry is the packed `rx_config_usb_joystick_t.raw` value for the corresponding input channel. This follows the existing raw PWM pattern and avoids duplicating bit layouts in backend JSON objects.

### POST `/config`

In the RX `UpdateConfiguration()` path:

1. Read up to 16 joystick entries.
2. Require exactly 16 entries when the field is present; do not silently accept a truncated mapping.
3. Reject values outside the 16-bit record range.
4. Decode every record into a temporary mapping array.
5. Validate enum values, axis uniqueness, positions 1-8, and total allocated buttons.
6. Return HTTP 400 with a short validation error before changing configuration if invalid.
7. Set all 16 values only after the complete mapping passes.
8. Commit through the existing receiver config path.

Validation and error reporting must be performed before the first `SetUSBJoystickChannel()` call to prevent partial updates on a rejected request.

Because normal `saveConfig()` reboots after configuration success, the existing reboot flow can rebuild the descriptor/report mapping from persistent config. Live descriptor changes are not supported. The UI should warn after Save that the device must be unplugged and reconnected for the host to load the new descriptor.

## Web UI

Add `src/html/src/pages/usb-joystick-panel.js` and import it from the RX side of `general-group.js`.

Add an RX-only `#joystick` route and menu item in `app.js`, shown only when `elrsState.settings.has_usb_joystick` is true.

### Layout

At the top of the page, show a warning: changing the number of configured axes or buttons changes the USB HID descriptor and requires unplugging and reconnecting the receiver before the PC will recognize the new layout.

Use one compact table-like row per input channel, matching the existing Connections page style:

- Input: CH1-CH16
- Type: None / Axis / Button
- Output:
  - Axis dropdown for axis mappings
  - Position count for button mappings
  - Disabled for None
- Invert: checkbox shown/enabled for Axis only

Prefer the established MUI table, checkbox, select, and compact-field patterns. On narrow screens, use a responsive stacked row rather than requiring an unsupported wide table interaction.

### UX Behavior

- Initialize from the packed config values.
- Default new axis rows to the first unused axis.
- Default new button rows to 1 position.
- Changing a row to `None` disables and retains hidden defaults in the form state.
- Disable duplicate axis choices in other rows when possible.
- Show a total allocated button count and remaining capacity.
- Disable Save for duplicate axes or more than 32 total buttons.
- Provide Reset to Defaults as a local form action that restores the 16 joystick records, then requires the normal Save. It must not call `/reset?config`, which resets unrelated receiver settings.
- Preserve the main-objective default mapping on reset.
- Explain that Save/reboot may change the USB descriptor and therefore requires unplug/replug for host re-enumeration.

### Save Behavior

The panel should pack the 16 mapping records and call `saveConfig()` with:

```js
saveConfig({
    'usb-joystick': packedMappings
}, successCallback)
```

`saveConfig()` already preserves PWM settings and reboots after a successful configuration update. The panel must not write an options blob or use a separate endpoint.

## Runtime and Safety

- Continue sending one complete report from validated configuration.
- Keep last-good disconnect behavior unchanged.
- A configuration mismatch must never cause stale partial mappings or out-of-range HID writes.
- Axis conversion remains outside the radio ISR.
- Multi-position decoding must remain low-cost: 16 mappings, simple integer arithmetic, and no allocation in the packet path.
- Button allocation must be precomputed when configuration loads if repeated sums become significant; otherwise it can be calculated in the mapper's bounded 16-entry loop.

## Unit Tests

Add mapper tests for:

- Main-objective defaults reproduce CH1-8 axes and CH9-16 single-position buttons.
- Every channel can be set to `None`.
- Each axis can be selected and inverted.
- Duplicate axis mappings fail validation.
- Invalid mapping types fail validation.
- 1-, 2-, 3-, and 8-position bins select exactly one button each.
- Minimum, boundaries, center, and maximum values select the expected positions.
- Extended CRSF values clamp to the first/last position.
- Button allocation follows CH order, not mapper type grouping.
- 32 allocated buttons are valid and 33 are invalid.
- Invalid snapshots preserve the previous report.
- The descriptor contains only configured axis usages and allocated buttons.
- Report size exactly matches the generated descriptor, including only required axis fields and button-byte padding.
- A mapping with no axes or buttons is rejected.

Add config migration tests where practical using the existing native test patterns:

- Version 11 fields survive migration.
- Joystick mappings default exactly as required.
- Version and magic values become 12/current RX config.

## Web Validation

Run:

- `npm run check:syntax`
- `npm run check:lint`
- RX and feature build variants from `src/html/package.json`

Verify manually in a browser:

1. Page is absent on non-S3 RX and TX targets.
2. Defaults match the main-objective mapping.
3. Every channel can switch among None, Axis, and Button.
4. Axis inversion packs and restores correctly.
5. Duplicate axes cannot be saved.
6. Button capacity updates as positions change.
7. Invalid requests receive HTTP 400 and leave stored config unchanged.
8. Save/reboot persists all values.
9. Re-enumeration exposes exactly the selected axes and allocated buttons, with unused usages absent.
10. Reset returns CH1-8 axes and CH9-16 one-position buttons.

## Firmware Validation

For quick iteration, compile only `Unified_ESP32S3_2400_RX_via_UART`.

After the implementation stabilizes, compile all S3 RX radio families and confirm C3/non-S3 RX targets still exclude the feature. Verify that a USB-JTAG build continues to clear `USE_USB_JOYSTICK` and does not expose the web capability.

## Hardware Validation

Physical testing must verify:

- All axis selections and inversion behavior.
- Every allowed multi-position count.
- Exactly one button active per button-mapped channel.
- Button allocation/order as displayed by the page.
- The 32-button limit and no descriptor/report mismatch.
- Unused axes and buttons do not appear to the operating system after unplug/replug.
- Last-known report retention after disconnect.
- Save, reboot, unplug/replug, reset, and persistent mapping recovery.
- HID + CDC coexistence under normal channel traffic.
- Report latency remains below 20 ms in normal operation.

## Completion Criteria

The side objective is complete when an ESP32-S3 receiver:

- Persists all 16 channel mapping records.
- Exposes capability and mapping data through `/config` only when supported.
- Provides a responsive RX web page for None, Axis, and multi-position Button mappings.
- Rejects duplicate axes and over-capacity button configurations.
- Produces a boot-time descriptor and report containing exactly the configured axes and allocated buttons.
- Persists mapping changes across reboot and supports host re-enumeration after unplug/replug.
- Preserves the main objective's default behavior after factory reset and v11 upgrade.
- Builds and retains existing USB, RF, UART, CDC, and USB-JTAG behavior.
