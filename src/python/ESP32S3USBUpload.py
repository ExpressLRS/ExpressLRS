# The TinyUSB joystick changes the USB VID/PID exposed by the ESP32-S3.
# Entering the ROM bootloader re-enumerates the device as USB Serial/JTAG,
# so PlatformIO must rediscover the new COM port before starting esptool.
Import("env")

import time

import serial
from serial.tools.list_ports import comports


TINYUSB_PIDS = (0x0001, 0x0002)
BOOTLOADER_PID = 0x1001


def port_identity(port):
    return (port.serial_number, port.location, port.hwid)


def bootloader_ports():
    return [port for port in comports()
            if port.vid == 0x303A and port.pid == BOOTLOADER_PID]


def set_option(flags, option, value):
    if option in flags:
        index = flags.index(option)
        flags[index:index + 2] = [option, value]
    else:
        flags.extend([option, value])


def prepare_upload(source, target, env):
    env.AutodetectUploadPort([env])
    upload_port = env.subst("$UPLOAD_PORT")

    selected = next((port for port in comports()
                     if port.device.lower() == upload_port.lower()), None)

    # HWCDC, ROM bootloader, older firmware, and unrelated ports use esptool directly.
    if not selected or selected.vid != 0x303A or selected.pid not in TINYUSB_PIDS:
        return

    # Snapshot existing bootloaders so another connected ESP32-S3 is not selected.
    existing = {port_identity(port) for port in bootloader_ports()}

    # Opening TinyUSB CDC at 1200 baud requests a reboot into the ROM bootloader.
    print("Resetting %s into the USB bootloader" % upload_port)
    try:
        serial.Serial(upload_port, baudrate=1200).close()
    except serial.SerialException:
        pass

    # Select the one new bootloader port once Windows/macOS/Linux has made it usable.
    deadline = time.monotonic() + 15
    bootloader_port = None
    while time.monotonic() < deadline:
        candidates = [port for port in bootloader_ports()
                      if port_identity(port) not in existing]
        if len(candidates) == 1:
            try:
                serial.Serial(candidates[0].device, baudrate=115200,
                              timeout=0.1).close()
                bootloader_port = candidates[0]
                break
            except serial.SerialException:
                pass
        time.sleep(0.1)

    if not bootloader_port:
        raise RuntimeError("USB bootloader port did not become ready")

    # Keep the ROM bootloader in place, then reboot into the flashed application.
    flags = list(env.get("UPLOADERFLAGS", []))
    set_option(flags, "--before", "no_reset")
    set_option(flags, "--after", "hard_reset")

    print("Uploading through %s" % bootloader_port.device)
    env.Replace(UPLOAD_PORT=bootloader_port.device, UPLOADERFLAGS=flags)


if "ESP32S3" in env["PIOENV"] and "_RX_VIA_UART" in env["PIOENV"].upper():
    env.AddPreAction("upload", prepare_upload)
    env.AddPreAction("uploadforce", prepare_upload)
