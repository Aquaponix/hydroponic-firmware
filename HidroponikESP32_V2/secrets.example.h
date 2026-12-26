#pragma once

// Salin file ini menjadi "secrets.h" di folder HidroponikESP32_V2/
// lalu isi kredensial Wi-Fi & Firebase lokal Anda.
// File "secrets.h" masuk .gitignore agar kredensial tidak ikut ter-push ke Git.
//
// Catatan: SECRET_FIREBASE_HOST ditulis TANPA "https://", path, atau slash di belakang.

#define SECRET_WIFI_SSID        "NAMA_WIFI_ANDA"
#define SECRET_WIFI_PASSWORD    "PASSWORD_WIFI_ANDA"
#define SECRET_FIREBASE_API_KEY "FIREBASE_WEB_API_KEY"
#define SECRET_FIREBASE_HOST    "your-project-default-rtdb.asia-southeast1.firebasedatabase.app"
#define SECRET_DEVICE_EMAIL     "device@example.com"
#define SECRET_DEVICE_PASSWORD  "PASSWORD_AKUN_PERANGKAT"
#define SECRET_OTA_PASSWORD     "PASSWORD_OTA_ANDA"
