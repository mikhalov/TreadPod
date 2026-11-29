// Copy this file to ota_secret.h (same folder) and set any long random password.
// ota_secret.h is gitignored. The board accepts Wi-Fi firmware updates only with it,
// and ota_upload.py sends it with the upload.
#pragma once
#define OTA_PASSWORD "change-me"
