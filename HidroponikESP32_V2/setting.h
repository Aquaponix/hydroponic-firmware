#pragma once
#include <stdint.h>

// Kredensial Wi-Fi & Firebase dimuat dari "secrets.h" (gitignored).
// Salin "secrets.example.h" -> "secrets.h" sebelum mengunggah ke ESP32.
// Jika "secrets.h" belum ada, fallback kosong dipakai agar tetap lulus compile & tes lokal via Serial.
#if defined(__has_include)
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#endif

#ifndef SECRET_WIFI_SSID
#define SECRET_WIFI_SSID ""
#endif
#ifndef SECRET_WIFI_PASSWORD
#define SECRET_WIFI_PASSWORD ""
#endif
#ifndef SECRET_FIREBASE_API_KEY
#define SECRET_FIREBASE_API_KEY ""
#endif
#ifndef SECRET_FIREBASE_HOST
#define SECRET_FIREBASE_HOST ""
#endif
#ifndef SECRET_DEVICE_EMAIL
#define SECRET_DEVICE_EMAIL ""
#endif
#ifndef SECRET_DEVICE_PASSWORD
#define SECRET_DEVICE_PASSWORD ""
#endif
#ifndef SECRET_OTA_PASSWORD
#define SECRET_OTA_PASSWORD ""
#endif

// Pengaturan utama HidroponikESP32_V2 untuk ESP32 DevKit 38-pin & PCB JLCPCB 100x100.

namespace config {
// Kredensial Wi-Fi & Firebase (Host TANPA https://, path, atau slash di belakang).
constexpr char WIFI_SSID[] = SECRET_WIFI_SSID;
constexpr char WIFI_PASSWORD[] = SECRET_WIFI_PASSWORD;
constexpr char FIREBASE_API_KEY[] = SECRET_FIREBASE_API_KEY;
constexpr char FIREBASE_HOST[] = SECRET_FIREBASE_HOST;
constexpr char DEVICE_EMAIL[] = SECRET_DEVICE_EMAIL;
constexpr char DEVICE_PASSWORD[] = SECRET_DEVICE_PASSWORD;
// ArduinoOTA (upload firmware via Wi-Fi lokal pada partisi Minimal SPIFFS 1.9MB APP with OTA).
// OTA otomatis nonaktif bila OTA_PASSWORD kosong agar port 3232 tidak terbuka tanpa autentikasi.
constexpr char OTA_HOSTNAME[] = "hidroponik-esp32";
constexpr char OTA_PASSWORD[] = SECRET_OTA_PASSWORD;
constexpr uint16_t OTA_PORT = 3232;

// Interval kerja firmware (milidetik).
// 12 ms menghasilkan jarak antar sampel ADS1115 = 24 ms (10 sampel = 240 ms = tepat 12 siklus penuh 50 Hz PLN -> tolak dengung 50/100 Hz 97,6%).
constexpr uint32_t CONTROL_TICK_MS = 12;
constexpr uint32_t SENSOR_MS = 1000;
constexpr uint32_t DHT_MS = 2500;
constexpr uint32_t DHT_BOOT_WAIT_MS = 2000;  // Tunggu stabilisasi daya awal DHT22 setelah boot.
constexpr uint32_t DHT_STALE_MS = 20000;     // Toleransi usia data DHT22 udara saat glitch EMI sesaat.
constexpr uint32_t DHT_BACKOFF_MS = 10000;   // Interval cek ulang saat DHT22 belum terpasang/gagal >= DHT_MAX_FAILS.
constexpr uint8_t  DHT_MAX_FAILS = 4;        // Jumlah gagal berturut-turut sebelum suhu/kelembapan ditandai invalid.
constexpr uint32_t TELEMETRY_MS = 5000;
constexpr uint32_t COMMAND_POLL_MS = 1500;
constexpr uint32_t HISTORY_MS = 300000;
constexpr uint32_t WARMUP_MS = 15000;
constexpr uint32_t MIX_MS = 60000;
constexpr uint32_t AB_GAP_MS = 2000;
constexpr uint32_t SENSOR_STALE_MS = 5000;
constexpr uint32_t HTTP_TIMEOUT_MS = 10000;
constexpr uint32_t WIFI_RETRY_MS = 15000;
constexpr uint32_t AUTH_RETRY_MS = 30000;
constexpr uint32_t WDT_TIMEOUT_MS = 15000;
constexpr uint32_t LCD_RETRY_MS = 5000;

// Mode Quiet-Window Sampling untuk instalasi 1 PSU 12V (pompa R5 berbagi PSU dengan PCB):
// Saat true, R5 dimatikan sebentar 20 detik setiap 3 menit (dan di 20 detik terakhir WARMUP/MIX)
// agar pembacaan pH & TDS diambil di air tenang bebas gangguan motor 12V, lalu dikunci (latched) selama R5 ON.
// Ubah ke false jika nanti pompa R5 sudah memakai adaptor 12V terpisah (GND terisolasi) atau isolator galvanik.
constexpr bool     QUIET_SAMPLE_R5 = true;
constexpr uint32_t R5_RUN_WINDOW_MS = 180000; // 3 menit sirkulasi aktif sebelum jendela ukur tenang berikutnya.
constexpr uint32_t R5_QUIET_MS = 20000;       // 20 detik jeda tenang R5 untuk mengukur pH/TDS bersih.
constexpr uint32_t R5_QUIET_SETTLE_MS = 14000;// 14 detik pertama stabilisasi; 6 detik terakhir dirata-ratakan.

// Mode Siklus DFT (Deep Flow Technique) adaptif siang/malam untuk pompa sirkulasi R5:
// Siang (06:00-18:00 WIB): 15 menit ON -> 15 menit OFF.
// Malam (18:00-06:00 WIB): 15 menit ON -> 45 menit OFF.
// Fallback bila jam NTP belum sinkron: 15 menit ON -> 15 menit OFF.
// Perintah manual/emergency dari aplikasi (SETPOMPA:0 / SETPOMPA:1 / TEST) selalu langsung dieksekusi.
constexpr bool     DFT_CYCLE_ENABLED = true;
constexpr int8_t   LOCAL_TZ_OFFSET_HOURS = 7;               // WIB (UTC+7).
constexpr uint8_t  DFT_DAY_START_HOUR = 6;                  // 06:00 WIB mulai jadwal siang.
constexpr uint8_t  DFT_NIGHT_START_HOUR = 18;               // 18:00 WIB mulai jadwal malam.
constexpr uint32_t DFT_ON_MS = 15UL * 60UL * 1000UL;        // 15 menit sirkulasi aktif.
constexpr uint32_t DFT_DAY_OFF_MS = 15UL * 60UL * 1000UL;   // 15 menit jeda siang.
constexpr uint32_t DFT_NIGHT_OFF_MS = 45UL * 60UL * 1000UL; // 45 menit jeda malam.

// Batas durasi dosing otomatis & ambang koreksi (anti-overshoot untuk tandon prototipe).
constexpr uint32_t MAX_PH_DOSE_MS = 1500;       // Maks 1.5 dtk per langkah agar pH tidak kebablasan.
constexpr uint32_t MAX_PH_NEAR_DOSE_MS = 600;   // Micro-pulse maks 0.6 dtk saat pH sudah dekat target (<=0.50 pH).
constexpr uint32_t MAX_AB_DOSE_MS = 2500;       // Maks 2.5 dtk per langkah agar TDS tidak melonjak melewati target.
constexpr uint32_t MAX_AB_NEAR_DOSE_MS = 850;   // Micro-pulse maks 0.85 dtk saat TDS sudah dekat target (<=200 ppm).
constexpr uint32_t MAX_PUMP_HOURLY_MS = 60000;
constexpr uint8_t  MAX_INEFFECTIVE_DOSES = 3;   // Kunci dosing jika 3x berturut-turut gagal/berlawanan arah.
constexpr float    PH_MIN_DOSE_PROGRESS = 0.02f;// Kemajuan minimal pH ke arah target pasca 1 siklus dosing+mix.
constexpr float    TDS_MIN_DOSE_PROGRESS = 10.0f;// Kemajuan minimal TDS (ppm) pasca 1 siklus dosing AB+mix.
constexpr float PH_DEADBAND = 0.20f;            // Rentang presisi pH: target +-0.20 (mis. 5.80-6.20 untuk target 6.00).
constexpr float PH_EXTREME_ERR = 1.50f;         // Jika |error pH| > 1.5, koreksi pH dulu agar nutrisi tidak mengendap.
constexpr float PH_NEAR_TARGET_ERR = 0.50f;
constexpr float TDS_DEADBAND = 50.0f;           // Rentang presisi TDS: kejar hingga minimal target - 50 ppm.
constexpr float TDS_NEAR_TARGET_ERR = 200.0f;
constexpr float PUMP_REFERENCE_ML10 = 20.0f;
constexpr float TDS_REFERENCE_C = 25.0f;      // Asumsi suhu AIR TANDON, bukan hasil DHT22 udara.
constexpr float TDS_RATED_MAX_PPM = 1000.0f;  // Rentang akurasi datasheet SEN0244 (informasi flag tds_range_ok).
constexpr float TDS_MAX_AUTO_DOSE_PPM = 2500.0f; // Batas keras dosing Nutrisi A/B (selaras target aplikasi 300-2500 ppm).
constexpr float SENSOR_EMA_ALPHA = 0.20f;     // Smoothing EMA pH & TDS (lebih halus; snap dikonfirmasi 2 sampel).
constexpr float CAL_PH7_VALUE = 7.00f;
constexpr float CAL_PH4_VALUE = 4.00f;        // Selaras buffer pH 4.00 & 7.00 (ubah ke 4.01f bila label sachet 4.01).
constexpr float CAL_TDS_MIN_PPM = 100.0f;
constexpr float CAL_TDS_MAX_PPM = 2500.0f;    // Mendukung 342, 500, 707, 1000, 1382, 1500 ppm s/d 2500 ppm.
constexpr bool AUTO_RESUME_R5_ON_BOOT = true; // Lanjutkan sirkulasi R5 otomatis pasca mati listrik bila sebelumnya ON.
constexpr unsigned EVENT_QUEUE_LENGTH = 32;
constexpr unsigned COMMAND_QUEUE_LENGTH = 4;

// I2C bersama untuk ADS1115 (U4) dan LCD 1602.
constexpr uint32_t I2C_HZ = 100000;
constexpr uint8_t ADS1115_ADDRESS = 0x48;
constexpr uint8_t ADS1115_PH_CHANNEL = 0;
constexpr uint8_t ADS1115_TDS_CHANNEL = 1;
constexpr uint8_t LCD_I2C_ADDRESSES[] = {0x27, 0x3F};
constexpr uint32_t SERIAL_BAUD = 115200;

// Server waktu NTP (timestamp cloud UTC milidetik).
constexpr char NTP_PRIMARY[] = "time.google.com";
constexpr char NTP_SECONDARY[] = "pool.ntp.org";
constexpr char NTP_TERTIARY[] = "time.cloudflare.com";

// Nilai default bila NVS belum pernah terisi.
constexpr float DEFAULT_PH_TARGET = 6.0f;
constexpr float DEFAULT_TDS_TARGET_PPM = 1000.0f;
constexpr float DEFAULT_PH7_VOLTS = 2.50f;
constexpr float DEFAULT_PH4_VOLTS = 3.00f;
constexpr float DEFAULT_TDS_FACTOR = 1.0f;
constexpr float DEFAULT_PUMP_ML10[4] = {20, 20, 20, 20}; // pH Up, pH Down, Nutrisi A, Nutrisi B.
}

// Pemetaan GPIO PCB 100x100.
namespace pins {
constexpr uint8_t PH = 34, TDS = 35, DHT = 4, SDA = 21, SCL = 22;
// Urutan kanal: R1=pH Up, R2=pH Down, R3=Nutrisi A, R4=Nutrisi B, R5=Sirkulasi, R6..R8=Cadangan (selalu OFF).
constexpr uint8_t RELAYS[8] = {16, 17, 18, 19, 25, 26, 27, 13};
// Polaritas relay terpisah per modul: true = Active-LOW (LOW=ON/HIGH=OFF), false = Active-HIGH (HIGH=ON/LOW=OFF).
constexpr bool RELAY_1_4_ACTIVE_LOW = true;   // Modul relay 4 ch pompa dosing (J5: R1..R4)
constexpr bool RELAY_5_8_ACTIVE_LOW = false;  // Modul relay pompa sirkulasi & cadangan (J11: R5..R8)
constexpr float PH_DIVIDER = (10.0f + 20.0f) / 20.0f;
}
