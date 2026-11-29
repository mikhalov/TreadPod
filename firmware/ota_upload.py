"""PlatformIO post-script for env:esp32dev_ota: Wi-Fi firmware update over HTTP.

POSTs firmware.bin (raw body) to http://<host>/update on the board (HTTP basic auth). Basic sends the password unencrypted, so use it on the home LAN only.
The password comes from include/ota_secret.h (gitignored), never from platformio.ini.
Host: TREADPOD_HOST environment variable, default treadpod.local.
"""
import os
import re

Import("env")  # noqa: F821  (provided by PlatformIO)

secret = os.path.join(env.subst("$PROJECT_DIR"), "include", "ota_secret.h")  # noqa: F821
with open(secret, encoding="ascii") as f:
    match = re.search(r'#define\s+OTA_PASSWORD\s+"([^"]+)"', f.read())
if not match:
    raise SystemExit("OTA_PASSWORD not found in include/ota_secret.h")

host = os.environ.get("TREADPOD_HOST") or "treadpod.local"
env.Replace(  # noqa: F821
    UPLOADCMD='curl --silent --show-error --fail-with-body -u "treadpod:%s" '
              '-H "Expect:" -H "Content-Type: application/octet-stream" --data-binary "@$SOURCE" "http://%s/update"' % (match.group(1), host))
