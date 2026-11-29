"""Flash the TreadPod firmware over USB on boards whose auto-reset fails ("Wrong boot mode 0x13").

Build first:  py -m platformio run -e esp32dev
Then run:     py tools\\flash_usb.py [COMx]
and, when it says so, hold BOOT, tap EN, release BOOT.

The script listens on the port without touching DTR/RTS. When the ESP32 ROM reports download mode,
it writes bootloader, partition table, boot_app0 and the app with esptool --before no-reset.
Without a port argument it picks the only USB serial port (CH340/CP210x) it finds.
"""
import os
import subprocess
import sys
import time

import serial  # pyserial ships with PlatformIO
from serial.tools import list_ports

FIRMWARE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(FIRMWARE, ".pio", "build", "esp32dev")
CORE = os.environ.get("PLATFORMIO_CORE_DIR") or os.path.expanduser(os.path.join("~", ".platformio"))
ESPTOOL = os.path.join(CORE, "packages", "tool-esptool", "esptool.exe" if os.name == "nt" else "esptool")
BOOT_APP0 = os.path.join(CORE, "packages", "framework-arduinoespressif32", "tools", "partitions", "boot_app0.bin")
WAIT_S = 600


def pick_port():
    if len(sys.argv) > 1:
        return sys.argv[1]
    ports = [p for p in list_ports.comports() if p.vid is not None]
    if len(ports) != 1:
        found = ", ".join(f"{p.device} ({p.description})" for p in ports) or "none"
        sys.exit(f"Pass the port explicitly, e.g. py tools\\flash_usb.py COM4. USB serial ports found: {found}")
    return ports[0].device


def main():
    images = [("0x1000", os.path.join(BUILD, "bootloader.bin")), ("0x8000", os.path.join(BUILD, "partitions.bin")),
              ("0xe000", BOOT_APP0), ("0x10000", os.path.join(BUILD, "firmware.bin"))]
    missing = [path for _, path in images + [("", ESPTOOL)] if not os.path.exists(path)]
    if missing:
        sys.exit("Missing (build first with py -m platformio run -e esp32dev):\n  " + "\n  ".join(missing))

    port = pick_port()
    link = serial.Serial()
    link.port, link.baudrate, link.timeout = port, 115200, 0.5
    link.dtr = link.rts = False
    link.open()
    print(f"Listening on {port}: hold BOOT, tap EN, release BOOT (waiting {WAIT_S} s)", flush=True)
    deadline, download = time.time() + WAIT_S, False
    while time.time() < deadline and not download:
        line = link.readline().decode(errors="replace").strip()
        if "boot:" in line or "waiting for download" in line:
            print(line, flush=True)
        download = "DOWNLOAD" in line or "waiting for download" in line
    link.close()
    if not download:
        sys.exit(f"No download mode seen in {WAIT_S} s")

    command = [ESPTOOL, "--chip", "esp32", "--port", port, "--baud", "460800", "--before", "no-reset",
               "--after", "hard-reset", "write-flash"]
    for offset, path in images:
        command += [offset, path]
    result = subprocess.run(command, capture_output=True, text=True)
    keys = ("Chip", "Wrote", "verified", "rror", "Hard")
    print("\n".join(l for l in (result.stdout + result.stderr).splitlines() if any(k in l for k in keys)))
    sys.exit(result.returncode)


if __name__ == "__main__":
    main()
