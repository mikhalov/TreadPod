# TreadPod

**Real treadmill speed on your COROS watch — zero manual pace fiddling, zero Strava duplicates.**

Indoor runs on a watch usually force a single fixed speed you have to type in by hand. TreadPod turns an **ESP32 board** (recommended) or the Windows PC next to your **KingSmith R2** (`KS-SC-BLR2C`) into a Bluetooth foot pod for your **COROS PACE 4**, streaming real belt speed once a second. The board also logs walks and runs locally. The watch still records its own workouts for **COROS EvoLab** and **COROS → Strava** sync.

Two ways to run the bridge:

| | ESP32 board ([firmware/](firmware/)) | Windows PC (desktop app) |
|---|---|---|
| Re-pair the watch after a restart | No: static BLE address | Yes: Windows rotates the address |
| PC must be on | No; the app only shows the board over Wi-Fi | Yes |
| Hardware | ESP-WROOM-32 dev board + any USB power | PC Bluetooth adapter with BLE peripheral role |

https://github.com/user-attachments/assets/377d5dba-282a-4d6e-974d-599f02aa4035

> **Status (2026-11-29):** the ESP32 bridge is in daily use: 13.5 min run with Wi-Fi on, no drops, 1.06 km on the watch vs 1.08 km in KS Fit. A 60 min run on 2026-11-29 left only fragments in the board history (treadmill link drops, then a board reboot); the firmware now resumes a workout after a drop and saves open workouts across reboots, not yet tested on a real run. Firmware updates go over Wi-Fi. The Windows app (**C# / .NET 8 + Avalonia UI**, **Velopack** installer) works either as the bridge itself or as a Wi-Fi monitor for the board; 38 app tests and 44 firmware tests pass. A full physical run on the C# PC bridge is still to do; its speed and cadence were verified with the Python prototype ([treadpod.py](treadpod.py)). Built and tested on KingSmith R2 + COROS PACE 4 — see [Other treadmills, watches & contributing](#other-treadmills-watches--contributing).

---

## How it works

```mermaid
flowchart LR
    R2["KingSmith R2<br/>(KS-SC-BLR2C)"]
    PC["TreadPod on Windows PC<br/>(WinRT BLE)"]
    W["COROS PACE 4<br/>(Indoor Run)"]
    S["COROS → Strava"]
    K["KS Fit"]

    PC -- "status poll, 1/s<br/>(read-only)" --> R2
    R2 -- "20-byte status" --> PC
    PC -- "RSC foot pod (0x1814):<br/>speed + cadence" --> W
    W --> S
    R2 -. "after run, from<br/>treadmill memory" .-> K
```

The diagram shows the PC bridge. Both sources play two Bluetooth Low Energy roles at the same time:

- **Read-only treadmill client.** Polls the R2 once a second with a single read-only command, preserving the treadmill's session memory for KS Fit.
- **Standard RSC foot pod (`0x1814`).** Advertises and sends `0x2A53` speed and cadence notifications while the watch is subscribed.
- **Connection policy.** By default the board searches on its own and keeps the link until the R2 drops. The PC bridge connects for the watch, as does the board when **Release the treadmill for KS Fit** is enabled. In that mode the bridge releases the link after the watch's 30 s grace period or 3 min of belt idle. After an idle release, the watch must leave for 30 s before the next workout.

### What you still do by hand

1. Use the treadmill remote to start, pause, and stop the belt. Open *Indoor Run* on the watch when you want a run.
2. After restarting the PC bridge, remove the old foot pod on the watch and add the new one. [Why Windows forces re-pairing](#the-random-ble-address-limitation)
3. For optional KS Fit history, enable **Release the treadmill for KS Fit** before the run if using the board. After release, open KS Fit, resume, and stop the belt so the R2 flushes its stored session.

---

## ESP32 board

[firmware/](firmware/) runs the foot pod and workout logger on an ESP32 (Arduino and NimBLE). An ESP-WROOM-32 board can run from a USB charger.

- **Static foot pod address:** the watch pairs once and reconnects after a board reset or power loss.
- **Automatic search.** Uses the saved NVS address when available. Otherwise, it checks devices named `KS…` or advertising `FE00` for notifying `FE01` and write-without-response `FE02`. Failed searches back off from 10 to 60 s. A watch subscription triggers an immediate attempt. With a workout suspended, the board retries immediately and then every 10 s.
- **Local history.** Belt motion without the watch starts a walk. A watch subscription switches an open walk to a run. The run ends when the 30 s watch grace period expires. Continued belt motion starts a new walk. Three minutes of belt idle ends a walk. LittleFS stores every run and walks with at least 120 s of belt motion.
- **Treadmill drops.** An R2 drop or 10 s without a status packet suspends the open workout for up to 10 minutes. The first known belt status resumes it if R2 time fell by at most 30 s and distance by at most 30 m. Positive time, distance and step deltas from the R2 fill the gap. Watch rules apply again on resume. If the window expires or the counters restart, the workout keeps the original drop time and reason.
- **Recovery.** The board saves an open workout to `/littlefs/open_workout.json` at the start, every 60 s, and when the kind changes. Suspended workouts stay open for checkpoints. At boot the board archives eligible checkpoints with `end_reason: "reboot"` and the checkpoint's end time. The checkpoint is removed after recovery or normal finish.
- **Optional Wi-Fi.** 2.4 GHz Wi-Fi adds NTP time (Europe/Kyiv) and the API at `http://treadpod.local`. The KS Fit release setting is off by default and persists in NVS.
- **Debug log.** The board keeps a 16 KB log and one rotated copy. Boot, R2 drops and timeouts, workout start and finish, and Wi-Fi down flush promptly. So do `Workout suspended` (reason), `Workout resumed` (gap and R2 deltas), and `Workout closed after drop` (window expired or counters restarted). Other lines can wait 30 s. On a soft reset, the board restores up to 20 valid recent lines from RTC memory.
- **R2 diagnostics.** Failed searches log once, then at most every 30 min until the R2 is found. The first failed reconnect after a drop checks for the R2's advertisement. Drop lines include 10 s of poll attempts, writes accepted by NimBLE, status packets, and HTTP requests, plus loop timing, radio readings, belt state, and heap. The poll uses write without response.

### Build and flash

The step-by-step guide from a blank board is [firmware/FIRMWARE.md](firmware/FIRMWARE.md): tools, secrets, first USB flash, Wi-Fi updates, checks after a flash, and troubleshooting. In short:

```powershell
cd firmware
copy include\wifi_secrets.example.h include\wifi_secrets.h   # SSID and password; gitignored
copy include\ota_secret.example.h include\ota_secret.h       # long random password for Wi-Fi updates; gitignored
py -m pip install platformio
py -m platformio test -e native     # bridge, protocol and workout tests on the PC (needs a MinGW g++)
py -m platformio run -e esp32dev    # build
py -m platformio run -e esp32dev -t upload --upload-port COM4   # first flash over USB
py -m platformio run -e esp32dev_ota -t upload                  # every later update, over Wi-Fi
```

If the USB upload fails with `Wrong boot mode 0x13`, run `py tools\flash_usb.py COM4` and hold **BOOT**, tap **EN**, release **BOOT** when it asks. The Wi-Fi update POSTs `firmware.bin` to `/update` with basic auth (user `treadpod`, password from `ota_secret.h`). The board writes it to the other app slot, answers `Update OK, rebooting` and restarts into it. Update only when `/status` shows `"session":null`.

### HTTP API

| Request | Returns |
|---|---|
| `GET /status` | Watch, belt, speed, cadence, steps, Wi-Fi, time, and drop counters. Includes `ksfit_release`, `session` (`null` or `kind`, `running_s`, `distance_m`, `steps`, `suspended`), `boot` (`count`, `reset_reason`, `previous_uptime_s`), `heap_free`, `heap_min`, `r2_rssi` (dBm or `null`), and `r2_search_failures` since boot. The session's `suspended` flag is true while waiting for R2 status after a drop. |
| `GET /boots` | Last 10 boots from NVS, newest first. Each has the same fields as `boot` plus `time`, filled in after NTP sync. Unknown previous uptime and wall time are `null`. |
| `GET /workouts?limit=N` | Saved workouts, newest first. `kind` is `walk` or `run`. Recovered entries use `end_reason: "reboot"`. New records and checkpoints include `resumes` (resume count) and `gap_s` (total seconds across resumed gaps). Both are zero before a resume. Records also include `boot_count`, `max_status_gap_ms`, `r2_rssi_min`, `r2_rssi_avg` (both `null` without a reading), and `http_requests`. The app reads entries without a kind as runs. |
| `POST /settings?ksfit_release=0\|1` | Saves the KS Fit release setting and returns 204. |
| `GET /log?lines=N` | Last debug log lines, including the rotated segment and pending lines. |
| `GET /treadmill` | Saved treadmill address (or `null`) and last seen name |
| `POST /treadmill/forget` | Forgets the saved treadmill; the next search finds it again |
| `POST /update` | Firmware image as the raw body, basic auth; replies and reboots into it (see [FIRMWARE.md](firmware/FIRMWARE.md#6-updates-over-wi-fi)) |

---

## Windows desktop app

Built with **C# (.NET 8)**, **Avalonia UI**, native `Windows.Devices.Bluetooth` WinRT APIs, and **Velopack**:

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/startup.png" width="310" alt="TreadPod tray popover after boot" /><br />
      <sub><b>Waiting in the tray:</b> reminds you to re-pair once after boot, vanishes automatically when COROS connects.</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/running.png" width="310" alt="TreadPod live run with pace and sparkline" /><br />
      <sub><b>Live run:</b> pace-first HUD, speed sparkline, cadence, steps, and R2 distance.</sub>
    </td>
  </tr>
</table>

- **Tray-first popover:** Lives cleanly in the system tray with a color-coded status dot (gray waiting · amber scanning/idle · green running · blue released for KS Fit · red Bluetooth off), optional stay-on-top pin, and an inline confirmation warning before quitting.
- **Sleep/wake aware:** Watches Windows power resume events, restarts GATT advertising automatically, and brings back the re-pair banner.
- **Two sources (`···` → Source):** **PC bridge** (default) runs the bridge on the PC. **Board** turns the app into a monitor for the ESP32 over Wi-Fi (host `treadpod.local` or an IP) and never starts Bluetooth, at launch or after switching. The same Status, History, and Log tabs show the board's live state, saved workouts, and log; the board's Wi-Fi, clock, drop counters, and saved treadmill (with **Forget treadmill**) show while the belt is idle. If the board stops answering, the app shows *Board unreachable* and zeroes the live readings. While the board waits for the treadmill after a drop, the session line adds *treadmill link lost*. History shows why each workout ended (including *board restarted*) and, for resumed workouts, how many drops and seconds without link.
- **Running view:** pace while running, or the speed itself below `2.5 km/h` (the watch's pace floor), a speed chart over roughly the last hour, cadence, and steps. In Board mode cadence is the measured one, so it drops to `0` when you step off the belt while the watch still gets the held value (see [cadence quirk](#coros-pace-4-0x1814-rsc)).
- **History & protocol log:** Saves completed PC-bridge runs to `%AppData%\TreadPod\sessions.json`, writes rolling debug logs to `%AppData%\TreadPod\logs\`, and offers 1-click Copy / Logs folder buttons in the **Log** tab. User data lives outside the install folder because running Setup over an existing install wipes `%LocalAppData%\TreadPod`; data left there by older versions is copied over on first start.
- **Clean install & uninstall:** Autostart toggle (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`) cleans up automatically when uninstalled via Velopack.
- **English / Ukrainian UI:** Built-in `EN | UK` language switch in the `···` settings menu (persisted with the source to `%AppData%\TreadPod\settings.json`).

### Download

Grab the latest Windows build from [**Releases**](https://github.com/mikhalov/TreadPod/releases/latest):

- **`TreadPod-win-Setup.exe`** *(recommended)* — 1-click Velopack installer (no UAC, Start Menu shortcut, clean uninstall).
- **`TreadPod-win-Portable.zip`** — portable archive (extract and run).

> Releases are compiled transparently from this repo via GitHub Actions. Because binaries are unsigned, Windows SmartScreen may show an *"unrecognized app"* prompt on first run — click **More info → Run anyway** (or verify `SHA256SUMS.txt`).

### Build, test, and install

```powershell
# 1. Run protocol, bridge state-machine, board client, and Avalonia headless-UI tests (38 tests)
dotnet test TreadPod.sln

# 2. Install Velopack CLI once, then build publish/ and package releases\TreadPod-win-Setup.exe (no UAC needed)
dotnet tool install -g vpk
.\build-installer.ps1            # uses system .NET 8 Desktop Runtime (~25.8 MB)
.\build-installer.ps1 -SelfContained   # bundles .NET 8 for machines without it

# 3. Smoke-check your PC Bluetooth adapter's BLE peripheral support
.\publish\TreadPod.App.exe --check-ble
```

### First pairing on the watch

1. Install and launch `TreadPod-win-Setup.exe` (installs to `%LocalAppData%\TreadPod\current\`, adds a Start Menu shortcut).
2. On the COROS watch: **System → Accessories → Add Bluetooth** → select the PC foot pod (or the board's, if you use the ESP32; then set **Source → Board** in the app).
3. Close/disconnect **KS Fit** on your phone (the R2 accepts one BLE client at a time), then open **Indoor Run** on the watch.

---

## The random BLE address limitation

Windows assigns a **new random Bluetooth address** to `GattServiceProvider` every time advertising starts, with no WinRT API to pin a static address ([Microsoft Q&A](https://learn.microsoft.com/en-us/answers/questions/1308165/how-to-set-a-static-device-address-for-the-ble-whe)). Because the watch bonds to the sensor's address, **leave TreadPod running via Windows autostart**. Note also that COROS PACE 4 rejects BLE SMP bonding for generic `0x1814` RSC foot pods (both passive `EncryptionRequired` and active Windows `PairAsync` fail), so bonding cannot bypass the random address rotation on restart. Unverified: whether sleep or multi-hour sessions also rotate the address.

If re-pairing ever gets annoying, here are the real ways out:

| Option | Cost | Verdict |
|---|---|---|
| **ESP32 board** running the whole bridge ([firmware/](firmware/)) | ~300 UAH *(estimate, not checked)* | **Recommended:** static BLE address, no PC needed. Works on an ESP-WROOM-32 (2026-11-28): the watch reconnects after a board reset without re-pairing; 13.5 min run with Wi-Fi on: no watch or treadmill drops, 1.06 km on the watch vs 1.08 km in KS Fit (<2 %), treadmill released 30 s after saving, KS Fit got the session |
| Dedicated USB BLE dongle + Bumble stack | dongle | Works, but still requires the PC to stay on |
| WSL2 + `usbipd` + BlueZ | free | Needs a custom WSL kernel; fragile |

---

## Field notes: protocol quirks we hit

Real-device packet captures and COROS `.FIT` inspection surfaced several non-obvious quirks that are baked into `TreadPod.Core`:

### KingSmith R2 (`KS-SC-BLR2C`)

Unlike qdomyos-zwift's text-based `0x1234` R2 driver, this hardware revision speaks the **WalkingPad protocol** (`kingsmithr1protreadmill` in qdomyos-zwift):

| Field | Detail |
|---|---|
| GATT UUIDs | Service `FE00` · Notify `FE01` · Write `FE02` (write without response) |
| Poll frame *(only command sent)* | `f7 a2 00 00 a2 fd` |
| Status frame *(20 bytes `f8 a2 … fd`)* | `[2]` state · `[3]` speed ×10 km/h · `[5:8]` time (s) · `[8:11]` distance (×10 m, unverified) · `[11:14]` steps · `[14]` target speed ×10 (big-endian; checksum ignored) |
| Belt states | `9 8 7 6` countdown · `1` running · `3` slowing · `0` stopped · unknown states (seen: `15`) ignored; speed is forwarded only in state `1` |

### COROS PACE 4 (`0x1814` RSC)

Measurement `0x2A53` (`0x04` flags, uint16 LE speed in `1/256 m/s`, uint8 cadence) with Feature `0x2A54 = 00 00`:

1. **Cadence is treated as strides/min and wraps at 128:** Sending `~95` showed `191 spm` on the watch, and `130` wrapped to `2`. TreadPod sends `steps/min ÷ 2`, capped at `127`.
2. **Cadence `0` while running breaks speed:** When RSC cadence drops to `0` mid-run, the watch ignores the pod's speed and invents its own (`16.5 km/h` instead of `6.0`). Because the R2 step counter occasionally stalls, TreadPod holds the last non-zero cadence (or `100 spm` fallback before the first step delta) while the belt runs, and sends `0` once the belt stops. The bridge cannot tell a stalled counter from you stepping off a running belt, so pause the watch (or stop the belt) when you step off; otherwise the watch keeps counting belt distance. The board also reports the measured cadence (`spm_measured`), which the app shows.
3. **2.5 km/h pace display floor:** Below `2.5 km/h` the watch displays `—` for pace, though it still records exact speed into the `.FIT` file. The app shows the speed instead.
4. **~15 s pre-start drop:** Observed on every test right before workout start; absorbed by the 30 s watch grace window.
5. **Foot pod only in run modes:** COROS uses a foot pod in run modes; *Walk → Indoor* ignores it. For walking, record *Indoor Run* and change the activity type in Strava afterwards.

---

## Verified vs. still untested

| Check | Result | Notes |
|---|---|---|
| PC adapter (`Realtek USB VID 13D3 PID 3571`, peripheral role) | ✅ | Verified via `treadpod_test.py` and `TreadPod.App.exe --check-ble` |
| Watch speed matches treadmill in `.FIT` | ✅ | `6.0 km/h → 1.67 m/s`, `4.5 → 1.25`, `2.0 → 0.55` |
| Cadence after `÷ 2` fix | ✅ | `51 spm` in COROS (`191` before) |
| Protocol, bridge timeouts & headless Avalonia UI (`dotnet test`) | ✅ | 38/38 passing + rendered UI screenshots |
| ESP32 firmware logic (`platformio test -e native`) | ✅ | 44/44 passing |
| ESP32 bridge on a real run | ✅ | 13.5 min with Wi-Fi on, no drops; 1.06 km watch vs 1.08 km KS Fit; R2 released 30 s after saving; KS Fit got the session |
| Watch reconnects after ESP32 reset | ✅ | No re-pairing |
| ESP32 finds the treadmill, ignores the `KS-REMOTE-01` remote | ✅ | `FE00` check; saved address reconnects in ~6 s after a treadmill restart |
| Firmware update over Wi-Fi (POST /update) | ✅ | Several updates on the real board; build time and boot count change |
| Workout resumes after a treadmill drop; open workout survives a reboot | ❓ | Native tests only; a 60 min run on 2026-11-29 split into pieces before this change |
| App in Board mode against the real board | ✅ | Live status, workouts, log over Wi-Fi; no Bluetooth started |
| KS Fit gets session after PC read treadmill | ✅ / ❓ | ✅ after `r2_probe.py`; ❓ after a full bridge run |
| Watch reconnects after app restart | ❌ | Expected: Windows assigns a new random BLE address |

**Still to verify on physical devices:** a full 4–8 km/h run on the C# PC bridge, the 3 min idle release on a live workout, COROS → Strava auto-sync on a bridged run, PC address stability over 1+ hour or sleep, treadmill link quality with the board placed far from the treadmill (signal was −77…−81 dBm), resume after a real treadmill drop, checkpoint recovery after a real reboot, and the cause of the 2026-11-29 board reboot (/boots now records reset reasons).

---

<details>
<summary><b>Python diagnostic scripts (original working prototype)</b></summary>

Tested on Python 3.14 (`KS*` prefix match on the first KingSmith device found; it can pick the `KS-REMOTE-01` remote, and so can the C# PC bridge, unlike the firmware):

```powershell
py -m pip install bleak winrt-Windows.Devices.Bluetooth winrt-Windows.Foundation winrt-Windows.Storage.Streams winrt-Windows.Devices.Bluetooth.GenericAttributeProfile
py treadpod_test.py                              # check peripheral role & send fake 8 <-> 10 km/h
py -W ignore::DeprecationWarning treadpod.py    # Python bridge
py treadpod.py --selftest                       # cadence math check (no radio)
py r2_probe.py                                  # raw read-only R2 status log
```

</details>

## Project layout

| Path | Role |
|---|---|
| [firmware](firmware) | ESP32 bridge: `lib/bridge` (protocol, lifecycle, workout, treadmill choice; tested natively), `src/main.cpp` (NimBLE, Wi-Fi, HTTP), `src/Telemetry.cpp` (LittleFS workouts and log), `tools/flash_usb.py` (manual BOOT+EN flash), `ota_upload.py` (Wi-Fi update), [FIRMWARE.md](firmware/FIRMWARE.md) (flashing guide) |
| [.claude/skills/treadpod-firmware](.claude/skills/treadpod-firmware/SKILL.md) | Claude Code skill: firmware work rules for agents on top of FIRMWARE.md |
| [src/TreadPod.Core](src/TreadPod.Core) | Pure C# protocol parsers (`R2Protocol`, `RscProtocol`), rolling `CadenceCalculator`, `BridgeEngine`, and the board HTTP client (`Board/`) |
| [src/TreadPod.App](src/TreadPod.App) | Avalonia UI tray popover, source switching (`AppSources`), WinRT BLE client/server, autostart, sleep/wake monitor, and JSON session store |
| [tests/TreadPod.Tests](tests/TreadPod.Tests) | xUnit protocol/bridge tests + `Avalonia.Headless.XUnit` click-through & screenshot tests |
| [build-installer.ps1](build-installer.ps1) | Publishes `TreadPod.App` and packs `releases\TreadPod-win-Setup.exe` via Velopack |
| [.github/workflows/release.yml](.github/workflows/release.yml) | Automated Windows release build (`Setup.exe`, `Portable.zip`, `SHA256SUMS.txt`) on `v*` tags |
| [treadpod.py](treadpod.py), [r2_probe.py](r2_probe.py), [treadpod_test.py](treadpod_test.py) | Original Python prototype & hardware diagnostic probes |

---

## Other treadmills, watches & contributing

TreadPod was built and tested for my own setup (**KingSmith R2 `KS-SC-BLR2C` + COROS PACE 4**, using both **ESP-WROOM-32** and **Windows 11**). The Bluetooth RSC (`0x1814`) foot-pod output is standard and may work with other watches that accept BLE foot pods, while the `FE00` WalkingPad protocol is shared across several KingSmith/WalkingPad models (`A1`, `C1`, `C2`, `P1`, `R1 Pro`, `R2`), though only the R2 has been physically tested here. Other hardware revisions or FTMS treadmills would need protocol adjustments.

Feel free to fork and adapt it for your own setup, submit a [compatibility report](https://github.com/mikhalov/TreadPod/issues/new?template=compatibility.yml), or open an [Issue](https://github.com/mikhalov/TreadPod/issues) or Pull Request to expand support for your treadmill, watch, or use case (a quick BLE service dump or `r2_probe.py` output is always helpful).

> **Why not an Android app on your main phone?** Testing with nRF Connect showed that the COROS PACE 4 maintains only one BLE link per phone: opening the COROS companion app kicks off the foot pod and takes over the connection. A dedicated spare Android device without the COROS app avoids that conflict.

---

## License

MIT — see [LICENSE](LICENSE).

Independent open-source project; not affiliated with or endorsed by KingSmith, COROS, or Strava. WalkingPad protocol interoperability notes informed by [qdomyos-zwift](https://github.com/cagnulein/qdomyos-zwift) and [ph4-walkingpad](https://github.com/ph4r05/ph4-walkingpad).
