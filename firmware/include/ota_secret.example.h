// Copy this file to ota_secret.h (same folder) and set any long random password.
// ota_secret.h is gitignored. The board accepts Wi-Fi firmware updates only with it,
// and ota_auth.py passes it to the uploader.
#pragma once
#define OTA_PASSWORD "change-me"
