# hydroponic-firmware (HidroponikESP32_V2)

Firmware ESP32 generasi V2 untuk sistem hidroponik NFT berbasis **ESP32 DevKit 38-pin (ESP32-WROOM-32U)** pada PCB 100×100 mm. Kompatibel penuh dengan format NVS 52-byte (`hydro_fresh`) dan kontrak Firebase RTDB v1 ([`docs/CONTRACT.md`](docs/CONTRACT.md)) yang digunakan aplikasi mobile (`hydroponic-mobile`) dan web (`hydroponic-web`).

## Fitur Utama V2

- **Quiet-Window Sampling (`QUIET_SAMPLE_R5 = true`)** untuk instalasi 1 PSU 12 V: menjeda pompa sirkulasi R5 selama 20 detik setiap 3 menit (serta 20 detik terakhir fase `WARMUP`/`MIX`) agar pengukuran pH & TDS diambil saat air tenang tanpa interferensi motor 12 V, dan mengunci (*latch*) pembacaan bersih selama R5 aktif.
- **Filter ADS1115 anti-dengung 50/100 Hz:** 10 sampel dengan jarak 24 ms (`240 ms` = 12 siklus penuh 50 Hz PLN) + *trimmed-mean* 8 nilai tengah (menolak dengung 50/100 Hz hingga 97,6% serta lonjakan tunggal).
- **Anti-spike EMA & toleransi gangguan:** konfirmasi 2 sampel sebelum *snap*, debounce glitch I²C ADS1115, serta *backoff* DHT22 15 detik agar error DHT22 tidak memblokir dosing air.
- **Hybrid Fuzzy Sugeno + Online Adaptive RLS:** kontrol pH dan nutrisi AB (urutan `A → jeda 2 detik OFF → B → mixing 60 detik`, A & B tidak pernah menyala bersamaan) dengan batas durasi per dosis dan *hourly dose budget* per pompa.
- **Arsitektur Dual-Core FreeRTOS & Ketahanan:**
  - Core 1 (`HydroControl`, 8 KB, Task Watchdog 15 detik): pembacaan sensor, state machine, relay, LCD 1602 auto-recovery tiap 5 detik, NVS ber-CRC32, serta `AUTO_RESUME_R5_ON_BOOT`.
  - Core 0 (`HydroCloud`, 16 KB): Wi-Fi, SNTP, Firebase Auth REST + RTDB REST dengan **HTTP/1.1 Keep-Alive**, conditional command clear (`ETag` + `If-Match`), dan antrean history 32 event.
  - Pre-set level OFF semua 8 relay via `gpio_set_level()` sebelum `pinMode(..., OUTPUT)` agar bebas *glitch* saat boot di ESP32 Arduino Core 3.x.

## Struktur Repositori

```text
hydroponic-firmware/
├── HidroponikESP32_V2/          # Sketch utama firmware ESP32 V2
│   ├── HidroponikESP32_V2.ino   # Entry point, task FreeRTOS, & handler Serial
│   ├── setting.h                # Konstanta sistem, pin GPIO, polaritas relay
│   ├── secrets.example.h        # Template kredensial Wi-Fi & Firebase (salin ke secrets.h)
│   ├── pins.h                   # Dokumentasi lengkap 38 pin fisik DevKit
│   ├── controller.{h,cpp}       # State machine, Quiet-Window, kalibrasi, safety budget
│   ├── fuzzy.{h,cpp}            # Hybrid Fuzzy Sugeno + Online Adaptive 1D RLS
│   ├── model.{h,cpp}            # Parser perintah, konversi sensor, struktur NVS
│   ├── ads1115.{h,cpp}          # Driver ADS1115 single-shot 10-sampel trimmed-mean
│   ├── hardware.{h,cpp}         # GPIO relay, DHT22, LCD PCF8574, NVS Preferences
│   ├── cloud.{h,cpp}            # Wi-Fi, SNTP, Firebase Auth/RTDB, history queue
│   ├── https.{h,cpp}            # Transport HTTPS/TLS bounded + Keep-Alive
│   ├── json_codec.h             # Encoder JSON telemetri & history (arena tetap 16 KB)
│   ├── shared.{h,cpp}           # Antrean statis antar-core
│   └── dosing_diagnostics.*     # Simulasi diagnostik Serial (MLPH / MLTDS)
├── kalibrasi/                   # Sketch mandiri untuk kalibrasi sensor di board
│   ├── ESP32_Kalibrasi_Tegangan_pH/  # Setel trimpot offset PH-4502C ke 2.500 V
│   ├── ESP32_Kalibrasi_pH/           # Kalibrasi 2 titik pH 7.00 & 4.00 ke NVS
│   └── ESP32_Kalibrasi_TDS/          # Kalibrasi TDS (default 1382 ppm) ke NVS
├── docs/
│   ├── CONTRACT.md              # Kontrak Firebase RTDB v1 (telemetry, command, history)
│   └── VALIDATION.md            # Catatan verifikasi & prosedur bench testing
├── tests/                       # Unit test native C++17 & uji kontrak Node.js
│   ├── run_tests.ps1
│   ├── v2_controller_test.cpp
│   ├── v2_contract_test.mjs
│   ├── https_test.cpp
│   ├── ads1115_test.cpp
│   └── stubs/
└── firebase.rules.json          # Security Rules RTDB referensi
```

## Persiapan & Upload (Arduino IDE / `arduino-cli`)

### 1. Board & Library

- **Board Package:** `esp32 by Espressif Systems` versi **3.3.x** (diuji di `3.3.12`)
- **Board:** `ESP32 Dev Module`
- **Partition Scheme:** `Huge APP (3MB No OTA/1MB SPIFFS)`
- **Erase All Flash Before Sketch Upload:** `Disabled` *(penting agar data kalibrasi di NVS tidak terhapus)*
- **Library Manager:**
  - `ArduinoJson` (Benoit Blanchon) **7.4.x**
  - `DHT sensor library` (Adafruit) **1.4.x**
  - `Adafruit Unified Sensor` **1.1.x**

### 2. Konfigurasi Kredensial Lokal

Salin file template [`HidroponikESP32_V2/secrets.example.h`](HidroponikESP32_V2/secrets.example.h) menjadi `HidroponikESP32_V2/secrets.h`:

```powershell
Copy-Item .\HidroponikESP32_V2\secrets.example.h .\HidroponikESP32_V2\secrets.h
```

Lalu isi `SECRET_WIFI_SSID`, `SECRET_WIFI_PASSWORD`, `SECRET_FIREBASE_API_KEY`, `SECRET_FIREBASE_HOST` (tanpa `https://` dan tanpa slash akhir), `SECRET_DEVICE_EMAIL`, dan `SECRET_DEVICE_PASSWORD`. File `HidroponikESP32_V2/secrets.h` sudah masuk `.gitignore` sehingga tidak ikut ter-commit.

> Jika `secrets.h` belum dibuat, firmware tetap dapat dikompilasi dan diuji secara lokal melalui Serial Monitor tanpa koneksi cloud.

### 3. Kompilasi & Upload via CLI

```powershell
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app --warnings all .\HidroponikESP32_V2
arduino-cli upload  --fqbn esp32:esp32:esp32:PartitionScheme=huge_app --port COM5 .\HidroponikESP32_V2
```

Buka Serial Monitor di **115200 baud** dengan line ending **Newline (`\n`)**.

## Pemetaan Pin & Polaritas Relay

Seluruh 38 pin fisik soket DevKit U2 didokumentasikan di [`HidroponikESP32_V2/pins.h`](HidroponikESP32_V2/pins.h).

| Fungsi | Jalur / GPIO | Konektor & Catatan |
|---|---|---|
| pH (PH-4502C) | ADS1115 `A0` (`0x48`) | J2 melalui pembagi R1 10k / R2 20k (`V_PO = V_ADC × 1.5`) |
| TDS (SEN0244) | ADS1115 `A1` (`0x48`) | J3, suplai 3,3 V |
| DHT22 | GPIO `4` | J4, pull-up eksternal 4,7 kΩ ke 3,3 V |
| I²C (ADS1115 & LCD 1602) | SDA `21` / SCL `22` | J7 via level shifter (LCD `0x27` / `0x3F`) |
| R1 pH Up | GPIO `16` | J5 pin 2 — **Active-LOW** (`RELAY_1_4_ACTIVE_LOW = true`) |
| R2 pH Down | GPIO `17` | J5 pin 3 — **Active-LOW** |
| R3 Nutrisi A | GPIO `18` | J5 pin 4 — **Active-LOW** |
| R4 Nutrisi B | GPIO `19` | J5 pin 5 — **Active-LOW** |
| R5 Sirkulasi | GPIO `25` | J11 pin 2 — **Active-HIGH** (`RELAY_5_8_ACTIVE_LOW = false`) |
| R6 / R7 / R8 (Cadangan) | GPIO `26` / `27` / `13` | J11 pin 3 / 4 / 5 — **Active-HIGH**, selalu OFF |

## Urutan Kalibrasi yang Disarankan

Lihat panduan lengkap pada [`kalibrasi/README.md`](kalibrasi/README.md):

1. **Penyetelan Offset PH-4502C (`2.500 V`):** Upload `kalibrasi/ESP32_Kalibrasi_Tegangan_pH`, *short* pin tengah BNC ke bodi BNC (atau celup buffer pH 7.00), lalu putar trimpot dekat konektor BNC sampai `V_PO = 2.500 V`.
2. **Upload Firmware Utama (`HidroponikESP32_V2`)** dengan `Erase All Flash: Disabled`.
3. **Kalibrasi 2 Titik pH & TDS** langsung dari Serial Monitor atau aplikasi:
   - Pastikan R5 mati (`SETPOMPA:0`).
   - Celup probe pH ke buffer **pH 7.00** → tunggu `st=1` → kirim `CALPH7`.
   - Bilas, celup probe pH ke buffer **pH 4.00** → tunggu `st=1` → kirim `CALPH4`.
   - Celup probe TDS ke larutan standar (mis. `1382 ppm` atau `691 ppm`) → tunggu `st=1` → kirim `CALTDS:1382`.
4. **Kalibrasi Debit Pompa Dosing:** Jalankan `TEST10:1`..`TEST10:4`, ukur volume air (mL), lalu simpan lewat `CALPUMP:<1..4>:<mL>`.
5. Kembalikan seluruh probe ke tandon dan aktifkan sirkulasi via `SETPOMPA:1`.

## Perintah Serial & Firebase

- **Operasi & Setpoint (Cloud & Serial):** `SETPOMPA:0|1`, `SETPH:<4.5..7.5>`, `SETTDS:<300..2500>`
- **Pengujian & Kalibrasi (Cloud & Serial):** `TEST:<1..5>`, `TEST10:<1..4>`, `CALPH7`, `CALPH4`, `CALTDS:<100..2500>`, `CALPUMP:<1..4>:<1..150>`
- **Diagnostik Lokal (Serial saja):**
  - `INFO` / `STATUS` — ringkasan heap, mode Quiet-Window, kalibrasi, dan status cloud
  - `QUIET:1` / `QUIET:0` — aktif/nonaktifkan Quiet-Window Sampling secara runtime (`1 PSU` vs `2 PSU`)
  - `MLPH:<pH>:<detik>` / `MLTDS:<ppm>:<detik>` — simulasi diagnostik dosing

## Pengujian Lokal

Jalankan seluruh suite unit test C++17 (kontroler V2, HTTP transport, ADS1115) dan validasi kontrak Firebase/JSON/pin:

```powershell
.\tests\run_tests.ps1
```
