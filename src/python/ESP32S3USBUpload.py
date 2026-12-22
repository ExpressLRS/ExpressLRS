# The TinyUSB joystick changes the USB VID/PID exposed by the ESP32-S3.
# Entering the ROM bootloader re-enumerates the device as USB Serial/JTAG,
# so PlatformIO must rediscover the new COM port before starting esptool.
Import("env")

import time

import serial
from serial.tools.list_ports import comports


TINYUSB_PIDS = (0x0001, 0x0002)
BOOTLOADER_PID = 0x1001


def find_port(pid):
    return next((port for port in comports()
                 if port.vid == 0x303A and port.pid == pid), None)


def prepare_upload(source, target, env):
    env.AutodetectUploadPort([env])
    upload_port = env.subst("$UPLOAD_PORT")

    selected = next((port for port in comports()
                     if port.device.lower() == upload_port.lower()), None)

    # PID 1001 is either the active HWCDC port or the ROM bootloader. In both
    # cases esptool's existing USB Serial/JTAG reset handling is correct.
    if not selected or selected.vid != 0x303A or selected.pid not in TINYUSB_PIDS:
        return

    print("Resetting %s into the USB bootloader" % upload_port)
    try:
        serial.Serial(upload_port, baudrate=1200).close()
    except serial.SerialException:
        pass

    deadline = time.monotonic() + 15
    bootloader_port = None
    while time.monotonic() < deadline:
        bootloader_port = find_port(BOOTLOADER_PID)
        if bootloader_port:
            try:
                serial.Serial(bootloader_port.device, baudrate=115200,
                              timeout=0.1).close()
                break
            except serial.SerialException:
                bootloader_port = None
        time.sleep(0.1)

    if not bootloader_port:
        raise RuntimeError("USB bootloader port did not become ready")

    flags = list(env.get("UPLOADERFLAGS", []))
    if "--before" in flags:
        index = flags.index("--before")
        flags[index:index + 2] = ["--before", "no_reset"]
    else:
        flags.extend(["--before", "no_reset"])

    print("Uploading through %s" % bootloader_port.device)
    env.Replace(UPLOAD_PORT=bootloader_port.device, UPLOADERFLAGS=flags)


if "ESP32S3" in env["PIOENV"] and "_RX_VIA_UART" in env["PIOENV"].upper():
    env.AddPreAction("upload", prepare_upload)
    env.AddPreAction("uploadforce", prepare_upload)
