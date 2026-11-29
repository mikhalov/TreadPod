# Firmware: build, flash, update

How to get TreadPod onto an ESP32 from zero, keep it updated, and check it after a flash. Commands are PowerShell on Windows, run from `firmware/` unless noted. What the firmware does is in the [README](../README.md#esp32-board).

## 1. What you need

| Item | Notes |
|---|---|
| ESP32 board | ESP-WROOM-32 dev board (tested with a CH340 USB chip). A USB charger powers it after flashing. |
| USB data cable | Charge-only cables show no COM port. |
| CH340 driver | Windows 11 usually installs it. Check Device Manager → Ports: `USB-SERIAL CH340 (COMx)`. |
| Python 3 | `py --version`. |
| PlatformIO | `py -m pip install platformio`. It downloads the ESP32 toolchain, esptool and NimBLE on the first build. |
| MinGW g++ | Only for the PC tests: `winget install BrechtSanders.WinLibs.POSIX.UCRT`. Open a new terminal afterwards. |
| curl | Built into Windows 10/11. Used for Wi-Fi updates. |

## 2. Secrets (once)

```powershell
copy include\wifi_secrets.example.h include\wifi_secrets.h   # SSID and password of a 2.4 GHz network
copy include\ota_secret.example.h include\ota_secret.h       # long random password for Wi-Fi updates
```

Both files are gitignored. Never commit them or paste their contents anywhere. The OTA password is compiled into the firmware, so after changing it, flash once with the old password (or over USB).

Without Wi-Fi credentials the board still works as a foot pod and logger, but has no clock, no API and no Wi-Fi updates.

## 3. Test and build

```powershell
py -m platformio test -e native     # bridge, protocol and workout logic on the PC
py -m platformio run -e esp32dev    # firmware build (the first run downloads several hundred MB of tools)
```

`test -e native` needs `g++` on `PATH`. If a terminal (or an agent shell) started before MinGW was installed, reload the path first:

```powershell
$env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')
```

## 4. First flash over USB

A blank board, or a board without Wi-Fi update support, needs USB once.

```powershell
py -m platformio run -e esp32dev -t upload --upload-port COM4
```

Many cheap boards fail here with `Wrong boot mode detected (0x13)`: the auto-reset circuit does not put the chip into download mode. Then use the helper script, which waits for you to do it by hand:

```powershell
py tools\flash_usb.py COM4
```

When it prints `Listening`, hold **BOOT**, tap **EN**, release **BOOT**. It writes the bootloader (`0x1000`), partition table (`0x8000`), `boot_app0` (`0xe000`) and the app (`0x10000`) from the last `esp32dev` build, then restarts the board. Without a port argument it uses the only USB serial port it finds.

The partition table is `min_spiffs.csv`: two 1.9 MB app slots (needed for Wi-Fi updates) and ~128 KB LittleFS for history and logs. Flashing the app keeps NVS (watch pairing, saved treadmill, boot history) and LittleFS (workouts). A full erase (`py -m platformio run -e esp32dev -t erase`) wipes all of that; the watch then has to pair again.

## 5. Check the first boot

```powershell
py -m platformio device monitor --port COM4    # Ctrl+C to exit
```

Expect `Boot #N, reset_reason=…`, then `Wi-Fi up, … IP 192.168.x.y` and `NTP synced`. After that, without the cable:

```powershell
(Invoke-WebRequest -UseBasicParsing http://treadpod.local/status).Content
```

If `treadpod.local` does not resolve, use the IP from the log or your router. Then pair the watch: see [First pairing on the watch](../README.md#first-pairing-on-the-watch).

## 6. Updates over Wi-Fi

Every later update goes over Wi-Fi, no cable or buttons:

```powershell
(Invoke-WebRequest -UseBasicParsing http://treadpod.local/status).Content   # "session":null = no workout open
py -m platformio run -e esp32dev_ota -t upload
```

- Update only when `session` is `null`. A reboot during a workout archives it as `end_reason: "reboot"` and starts a new record.
- Success ends with `Update OK, rebooting`. The board is back in ~15 s.
- Set `$env:TREADPOD_HOST = "192.168.x.y"` when mDNS is unreliable.
- The PC sends `firmware.bin` as a raw HTTP POST to `/update` with basic auth (user `treadpod`). The board connects nowhere, so no firewall rule is needed. Basic auth is unencrypted: home network only.
- If an update leaves the board unreachable, flash over USB (section 4). Do not count on an automatic fallback to the previous app slot.

## 7. Check after every flash

| Check | Expect |
|---|---|
| `GET /status` → `firmware_build_time` | The time of your build. |
| `GET /status` → `boot` | `count` +1, `reset_reason` `sw` after a Wi-Fi update, `poweron` or `ext` after USB. |
| `GET /log?lines=30` | `Firmware upload start/written`, then `Boot #N` with the new build, `Wi-Fi up`, `NTP synced`. |
| `GET /boots` | Recent boots. `brownout`, `panic`, `int_wdt` or `task_wdt` mean a crash or power problem, not an update. |

`firmware_build_time` comes from `__DATE__ __TIME__` in `src/Telemetry.cpp`, so it changes only when that file recompiles. PlatformIO tracks content, not file dates, so `touch` does not help. To force a fresh stamp, rebuild with a throwaway flag:

```powershell
$env:PLATFORMIO_BUILD_FLAGS = "-DTREADPOD_BUILD_STAMP=$(Get-Date -Format HHmmss)"; py -m platformio run -e esp32dev_ota -t upload; Remove-Item Env:PLATFORMIO_BUILD_FLAGS
```

## 8. Troubleshooting

| Symptom | Cause and fix |
|---|---|
| No COM port | Charge-only cable or missing CH340 driver. |
| `Wrong boot mode detected (0x13)` | Auto-reset does not work on this board. Use `tools\flash_usb.py` (section 4). |
| `could not open port` | The port is busy: close the serial monitor or any other app using it. |
| Wi-Fi update: `401` | `ota_secret.h` differs from the password the board was built with. Use the old one once, or flash over USB. |
| Wi-Fi update: host not found | mDNS failed. Set `TREADPOD_HOST` to the IP. |
| `firmware_build_time` unchanged | `Telemetry.cpp` did not recompile (section 7), not a failed update. Check `/log` for `Firmware upload written`. |
| `test -e native`: `g++` not found | Reload `PATH` (section 3). |
| Board reboots by itself | Read `GET /boots` and the `--- last lines before reset ---` block in `/log`. `brownout` points at power (charger, cable). |

Why not `espota` (PlatformIO's built-in OTA): it makes the board connect back to the PC, and the Windows firewall blocks that on Public networks. The HTTP upload avoids it.

## 9. Rules when changing the firmware

- Pure logic (bridge state machine, protocol parsing, workout accounting) lives in `lib/bridge` and gets native tests in `test/test_bridge`. Run them before every flash.
- Only the Wi-Fi task touches LittleFS. Values shared between the BLE loop and the Wi-Fi task are atomics or go through the existing queues. `StatusReport` stays trivially copyable.
- Do not add log flushing or other work to the `/update` path before the restart. It once broke the upload response (curl saw a reset connection).
- Keep the watch protocol, the cadence hold rule, the single treadmill poll command, the 30 s watch grace and the 10 s status timeout unless the change is about them. The [field notes](../README.md#field-notes-protocol-quirks-we-hit) explain why each exists.
