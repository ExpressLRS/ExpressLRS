# Targets

- esp32s3-rx.ini

# Goal

- Allow an ESP32S3-based receiver to act as a PC USB Joystick without the need for a second microcontroller to translate CRSF to axis and buttons

# Main Objective

- Provide a USB HID Joystick available from an ESP32S3 ELRS Receiver's USB port that maps the incoming channels to buttons and axis.
- Statically map channels 1-8 to 8 axis (x, y, z, rX, rY, rZ, slider, dial)
- Statically map channel 9-16 to 8 buttons (1, 2, 3, 4, 5, 6, 7, 8)
- On disconenct, keep last known good values

# Side Objectives

- Make the mapping between the incoming channels and USB HID Joystick configurable using the ELRS Rx's web configuration page
    - Each channel should be set to type "Axis", "Button", or "None".
    - If "Axis" is selected, then the resulting USB axis should be set, along with an "invert" option.
    - If "Button" is selected then the number of positions should also be provided, defaulting to 1.
        - The channel range is divided into the number of positions such that a button is active for each position. i.e "Positions: 3" would mean that, with a channel range of 0 to 1000, 0->333 presses the first button, 334->666 presses the second button, and 667->1000 presses the third button.
    - If "None" is selected, no mappings to that channel are made.
- The configuration must persist
- The user is expected to unplug and re-plug in the device when the descriptor changes, so only used axis and buttons should be reported.

# Stretch objectives

- Make the mapping between the incoming channels and USB HID Joystick configurable from the ELRS transmitter

# Considerations

- Keep in the style of existing code, and keep inline with any discoverable coding style and contribution guides
- No physical board is currently available to hardware test again. Assume that the USB port available is the built-in OTG port.
- Check for any conflicting usage of the USB OTG port that would prevent these features from being implemented before starting.