# Agent notes for TreadPod

What the project is and how it fits together: [README.md](README.md).

## Firmware (`firmware/`)

Before building, flashing or changing the firmware, read [firmware/FIRMWARE.md](firmware/FIRMWARE.md). It is the single source for tools, flashing (USB and Wi-Fi), checks after a flash and the code rules.

Always, even without reading it:

- Never read, print, diff or commit `firmware/include/wifi_secrets.h` or `firmware/include/ota_secret.h`. Only the `.example.h` files are readable.
- Flash only when `GET /status` on the board shows `"session":null` (no open workout), checked right before the upload.
- Do not add work (logging, flushing) to the `/update` handler before the restart.
- A flash is done only when `/status` shows the new `firmware_build_time`.
