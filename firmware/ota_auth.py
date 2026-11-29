"""PlatformIO pre-script for env:esp32dev_ota.

Reads OTA_PASSWORD from include/ota_secret.h (gitignored) and passes it to espota,
so the password never lives in platformio.ini. Defaults the upload address to treadpod.local.
"""
import os
import re

Import("env")  # noqa: F821  (provided by PlatformIO)

secret = os.path.join(env.subst("$PROJECT_DIR"), "include", "ota_secret.h")  # noqa: F821
with open(secret, encoding="ascii") as f:
    match = re.search(r'#define\s+OTA_PASSWORD\s+"([^"]+)"', f.read())
if not match:
    raise SystemExit("OTA_PASSWORD not found in include/ota_secret.h")

env.Append(UPLOADERFLAGS=["--auth=" + match.group(1)])  # noqa: F821
if not env.subst("$UPLOAD_PORT"):  # noqa: F821
    env.Replace(UPLOAD_PORT=os.environ.get("TREADPOD_HOST") or "treadpod.local")  # noqa: F821
