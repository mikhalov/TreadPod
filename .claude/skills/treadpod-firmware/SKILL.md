---
name: treadpod-firmware
description: Build, test, flash (USB or Wi-Fi) and verify the TreadPod ESP32 firmware in firmware/. Use for any firmware change, "залий", "проший", "онови плату", a board that rebooted or will not take an update, or reading the board's /status, /log and /boots.
---

# TreadPod firmware

The full procedure for people and agents is [firmware/FIRMWARE.md](../../../firmware/FIRMWARE.md). Read it before the first flash in a session. This file adds only what an agent must do differently.

## Hard rules

- Never read, print, grep, diff or commit `firmware/include/wifi_secrets.h` or `firmware/include/ota_secret.h`. Only their `.example.h` files are yours to read. The user types the real Wi-Fi password themselves.
- Do not flash while a workout is open. Fetch `http://treadpod.local/status` (or the IP) live right before the upload and continue only if `"session":null`. If a workout is open, say so and wait.
- Do not add logging, flushing or other work to `receiveFirmware` / `finishFirmwareUpdate` or the `/update` route.

## Order of work

1. Native tests: `py -m platformio test -e native` from `firmware/`. Agent shells often miss MinGW: run the `$env:Path = …Machine…User` line from FIRMWARE.md section 3 in the same command.
2. Build: `py -m platformio run -e esp32dev`.
3. Flash:
   - Board already runs this firmware and is on Wi-Fi: `py -m platformio run -e esp32dev_ota -t upload` (run in the background or with a long timeout, it takes ~1.5 min).
   - Otherwise USB. Try `-t upload --upload-port COMx` once; on `Wrong boot mode 0x13` start `py tools\flash_usb.py COMx` in the background and tell the user to hold BOOT, tap EN, release BOOT. Only plugging in the cable and pressing the buttons need the user; do everything else yourself. Find the port with `py -c "from serial.tools import list_ports; print([(p.device, p.description) for p in list_ports.comports()])"`.
4. Verify live (FIRMWARE.md section 7): `firmware_build_time` is the new build, `boot.count` went up, `/log` shows the new `Boot #N`, `Wi-Fi up`, `NTP synced`. Report the build time as proof. If the stamp did not change, check `/log` for `Firmware upload written` before calling it a failure.

## Facts that cost time before

- `espota` is not an option on this PC (firewall blocks the board connecting back). Use the HTTP upload.
- `firmware_build_time` changes only when `src/Telemetry.cpp` recompiles; `touch` does nothing. Force with `PLATFORMIO_BUILD_FLAGS` (FIRMWARE.md section 7).
- An unexplained reboot: read `/boots` (`reset_reason`, `previous_uptime_s`) and the `--- last lines before reset ---` block in `/log` before guessing.
- Threading rules (LittleFS only from the Wi-Fi task, atomics or queues across tasks, trivially copyable `StatusReport`) are in FIRMWARE.md section 9. Check a diff against them before flashing.
