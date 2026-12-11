<div align="center">

# Hidroponik Pintar | Firmware

Firmware ESP32 untuk pemantauan sensor, otomasi dosing nutrisi dan pH, serta integrasi Firebase Realtime Database pada sistem hidroponik.

![ESP32](https://img.shields.io/badge/ESP32-Arduino%20Core%203.3.x-E7352C?logo=espressif&logoColor=white)
![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![FreeRTOS](https://img.shields.io/badge/FreeRTOS-Dual%20Core-2F855A)
![Firebase](https://img.shields.io/badge/Firebase-Authentication%20%2B%20RTDB-DD2C00?logo=firebase&logoColor=white)

[Mobile](https://github.com/Aquaponix/hydroponic-mobile) · [Web](https://github.com/Aquaponix/hydroponic-web) · [Firmware](https://github.com/Aquaponix/hydroponic-firmware)

</div>

---

## Sekilas

Firmware untuk **ESP32-WROOM-32U (DevKit 38-pin)** pada PCB kontroler hidroponik 100×100 mm. Perangkat membaca sensor pH dan TDS melalui ADC eksternal ADS1115 16-bit serta suhu/kelembapan udara melalui DHT22, menjalankan kendali dosing otomatis berbasis **Hybrid Fuzzy Sugeno + Online Adaptive RLS**, menampilkan status pada LCD 1602 I²C, dan menyinkronkan telemetri, riwayat, serta perintah secara aman melalui Firebase Realtime Database.

## Fitur

| Modul | Kemampuan |
| --- | --- |
| Akuisisi Sensor | Pembacaan ADS1115 10 sampel (*trimmed-mean* 8 nilai tengah, 12 siklus penuh 50 Hz PLN) untuk meredam dengung 50/100 Hz dan *spike*, dilengkapi EMA adaptif serta *backoff* non-blocking untuk DHT22. |
| Quiet-Window Sampling | Penjedaan otomatis pompa sirkulasi R5 selama 20 detik setiap 3 menit (dan akhir fase *warmup*/*mixing*) untuk pengukuran pH/TDS yang stabil pada instalasi satu PSU 12 V, dengan penguncian (*latch*) pembacaan bersih saat R5 aktif. |
| Kontrol Otomatis | Hybrid Fuzzy Sugeno + Online Adaptive 1D RLS untuk dosing pH Up, pH Down, serta Nutrisi A & B secara berurutan (`A -> jeda 2 dtk -> B -> mixing 60 dtk`) tanpa aktivasi bersamaan. |
| Keamanan Aktuator | Pre-set level OFF seluruh 8 kanal relay sebelum `pinMode` (bebas *glitch* saat boot), batas durasi per dosis, kuota dosing per jam per pompa, *Task Watchdog* 15 detik, dan pemulihan otomatis status R5 pasca listrik padam. |
| Antarmuka Lokal | Layar LCD 1602 I²C dengan deteksi otomatis (`0x27`/`0x3F`) serta *auto-recovery* berkala, ditambah antarmuka Serial 115200 baud untuk kontrol, kalibrasi, dan diagnostik lokal. |
| Integrasi Cloud | Autentikasi perangkat Firebase (Email/Password + refresh token), koneksi TLS/HTTPS dengan HTTP/1.1 Keep-Alive, sinkronisasi waktu NTP, mailbox perintah kondisional (`ETag`/`If-Match`), dan antrean riwayat 32 event. |
| Kalibrasi & Penyimpanan | Kalibrasi 2 titik pH (7.00 & 4.00), kalibrasi TDS, serta kalibrasi debit 4 pompa dosing yang disimpan persisten di NVS dengan verifikasi CRC32. |

## Arsitektur

Firmware memisahkan eksekusi waktu-nyata dan jaringan pada dua core ESP32 menggunakan antrean statis tanpa alokasi heap dinamis pada jalur kontrol:

```mermaid
flowchart LR
  Sensors[ADS1115 pH/TDS & DHT22] --> Core1[Core 1: HydroControl]
  Core1 --> Relays[8-Channel Relay R1-R8]
  Core1 --> LCD[LCD 1602 I2C]
  Core1 <--> NVS[NVS Flash + CRC32]
  Core1 <--> Queues[Static FreeRTOS Queues]
  Queues <--> Core0[Core 0: HydroCloud]
  Core0 --> Auth[Firebase Auth REST]
  Core0 <--> RTDB[Firebase Realtime Database]
  RTDB <--> Apps[Aplikasi Mobile & Web]
```

## Teknologi

| Bagian | Teknologi |
| --- | --- |
| Mikrokontroler | ESP32 Dev Module (`ESP32-WROOM-32U`, 38-pin DevKit, Dual Core 240 MHz) |
| Framework & Bahasa | Arduino-ESP32 Core `3.3.x`, C++17, FreeRTOS |
| Sensor & Antarmuka | ADS1115 (16-bit I²C ADC), PH-4502C, Gravity TDS SEN0244, DHT22, LCD 1602 PCF8574 |
| Library Utama | `ArduinoJson 7.4.x`, `Adafruit DHT 1.4.x`, `Adafruit Unified Sensor 1.1.x` |
| Cloud & Keamanan | Firebase Auth REST, Firebase RTDB REST over TLS (root CA bundle bawaan), SNTP |
| Pengujian | Unit test native C++17 (`g++`) dan validasi kontrak skema (`Node.js`) |

## Struktur repository

| Path | Tanggung jawab |
| --- | --- |
| `HidroponikESP32_V2/` | Sketch utama firmware, kontroler, driver sensor/aktuator, transport HTTPS, dan klien Firebase |
| `HidroponikESP32_V2/setting.h` | Konstanta operasional, pemetaan GPIO, dan polaritas modul relay |
| `HidroponikESP32_V2/secrets.example.h` | Template kredensial Wi-Fi dan Firebase lokal |
| `HidroponikESP32_V2/pins.h` | Dokumentasi lengkap 38 pin fisik soket DevKit pada PCB |
| `kalibrasi/` | Sketch mandiri untuk penyetelan offset tegangan pH (`2.500 V`), kalibrasi pH, dan kalibrasi TDS |
| `docs/CONTRACT.md` | Spesifikasi kontrak data Firebase RTDB (`telemetry`, `command`, `history`) |
| `docs/VALIDATION.md` | Ringkasan verifikasi sistem dan prosedur *bench testing* |
| `firebase.rules.json` | Referensi Security Rules Firebase Realtime Database |
| `tests/` | Suite unit test native C++17 dan uji konsistensi kontrak JSON/rules/pin |

## Pemetaan pin dan aktuator

Dokumentasi lengkap seluruh 38 pin fisik tersedia di [`HidroponikESP32_V2/pins.h`](HidroponikESP32_V2/pins.h).

| Fungsi | Jalur / GPIO | Konektor & Keterangan |
| --- | --- | --- |
| Sensor pH (PH-4502C) | ADS1115 `A0` (`0x48`) | J2 melalui pembagi tegangan 10k / 20k (`V_PO = V_ADC × 1.5`) |
| Sensor TDS (SEN0244) | ADS1115 `A1` (`0x48`) | J3, suplai 3,3 V |
| Sensor DHT22 | GPIO `4` | J4, pull-up eksternal 4,7 kΩ ke 3,3 V |
| Bus I²C (ADS1115 & LCD) | SDA `21` / SCL `22` | J7 melalui level shifter (LCD `0x27` / `0x3F`) |
| R1 — Pompa pH Up | GPIO `16` | J5 pin 2 — Active-LOW (`RELAY_1_4_ACTIVE_LOW = true`) |
| R2 — Pompa pH Down | GPIO `17` | J5 pin 3 — Active-LOW |
| R3 — Pompa Nutrisi A | GPIO `18` | J5 pin 4 — Active-LOW |
| R4 — Pompa Nutrisi B | GPIO `19` | J5 pin 5 — Active-LOW |
| R5 — Pompa Sirkulasi | GPIO `25` | J11 pin 2 — Active-HIGH (`RELAY_5_8_ACTIVE_LOW = false`) |
| R6 / R7 / R8 — Cadangan | GPIO `26` / `27` / `13` | J11 pin 3 / 4 / 5 — Active-HIGH, selalu OFF |

## Prasyarat

- Arduino IDE 2 atau `arduino-cli` dengan board package **esp32 by Espressif Systems `3.3.x`**.
- Library dari Library Manager:
  - `ArduinoJson` (`7.4.x`)
  - `DHT sensor library` (`1.4.x`)
  - `Adafruit Unified Sensor` (`1.1.x`)
- Project Firebase dengan **Email/Password Authentication** aktif untuk akun perangkat serta aturan akses dari [`firebase.rules.json`](firebase.rules.json).
- *(Opsional untuk pengujian lokal)* Compiler C++17 (`g++`) dan Node.js.

## Instalasi

```powershell
git clone https://github.com/Aquaponix/hydroponic-firmware.git
cd hydroponic-firmware
Copy-Item .\HidroponikESP32_V2\secrets.example.h .\HidroponikESP32_V2\secrets.h
```

## Konfigurasi

### Kredensial lokal (`secrets.h`)

Isi nilai pada `HidroponikESP32_V2/secrets.h` (file ini masuk `.gitignore` dan tidak di-commit ke repository):

| Makro | Keterangan |
| --- | --- |
| `SECRET_WIFI_SSID` | SSID jaringan Wi-Fi 2,4 GHz |
| `SECRET_WIFI_PASSWORD` | Kata sandi Wi-Fi |
| `SECRET_FIREBASE_API_KEY` | Firebase Web API Key |
| `SECRET_FIREBASE_HOST` | Hostname RTDB tanpa `https://` dan tanpa slash akhir |
| `SECRET_DEVICE_EMAIL` | Email akun perangkat pada Firebase Authentication |
| `SECRET_DEVICE_PASSWORD` | Kata sandi akun perangkat |

> Tanpa `secrets.h`, firmware tetap dapat dikompilasi dan dioperasikan secara lokal melalui Serial Monitor tanpa koneksi cloud.

### Path Firebase Realtime Database

| Path | Kegunaan |
| --- | --- |
| `hidroponik/telemetry` | Snapshot pembacaan sensor, status relay, kalibrasi, dan acknowledgement perintah |
| `hidroponik/command` | Mailbox perintah tunggal yang dibersihkan secara kondisional (`ETag`/`If-Match`) |
| `hidroponik/history` | Log riwayat telemetri, dosing, kalibrasi, pengujian, dan error |
| `allowed_devices/<uid>` | Whitelist UID akun perangkat ESP32 (`true`) |

### Penyesuaian parameter operasional

Konstanta interval, deadband, batas durasi dosing, polaritas relay, dan mode *Quiet-Window Sampling* (`QUIET_SAMPLE_R5`) dapat disesuaikan di [`HidroponikESP32_V2/setting.h`](HidroponikESP32_V2/setting.h).

## Kompilasi dan upload

Pengaturan board di Arduino IDE:

- **Board:** `ESP32 Dev Module`
- **Partition Scheme:** `Huge APP (3MB No OTA/1MB SPIFFS)`
- **Erase All Flash Before Sketch Upload:** `Disabled` *(mempertahankan data kalibrasi NVS)*
- **Serial Monitor:** `115200 baud`, line ending `Newline`

Atau melalui `arduino-cli` (sesuaikan port `COM5`):

```powershell
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app --warnings all .\HidroponikESP32_V2
arduino-cli upload  --fqbn esp32:esp32:esp32:PartitionScheme=huge_app --port COM5 .\HidroponikESP32_V2
```

## Kalibrasi dan perintah

### Urutan kalibrasi perangkat

Panduan lengkap sketch mandiri tersedia di [`kalibrasi/README.md`](kalibrasi/README.md).

1. **Offset tegangan PH-4502C (`2.500 V`):** Unggah sketch pada `kalibrasi/ESP32_Kalibrasi_Tegangan_pH/`, hubungkan singkat pin tengah BNC ke bodi BNC (atau celup ke buffer pH 7.00), lalu putar trimpot dekat konektor BNC hingga terbaca `V_PO = 2.500 V`.
2. **Unggah firmware utama** dengan opsi `Erase All Flash` nonaktif.
3. **Kalibrasi pH & TDS:** Pastikan R5 mati (`SETPOMPA:0`), celup probe pH ke buffer **pH 7.00** lalu kirim `CALPH7`, bilas dan celup ke buffer **pH 4.00** lalu kirim `CALPH4`, kemudian celup probe TDS ke larutan standar dan kirim `CALTDS:<ppm>`.
4. **Kalibrasi debit pompa:** Jalankan `TEST10:1` hingga `TEST10:4`, ukur volume keluaran dalam gelas ukur (mL), lalu simpan melalui `CALPUMP:<1..4>:<mL>`.
5. Kembalikan seluruh probe ke tandon dan aktifkan sirkulasi melalui `SETPOMPA:1`.

### Daftar perintah

| Perintah | Kanal | Fungsi |
| --- | --- | --- |
| `SETPOMPA:0\|1` | Cloud & Serial | Mematikan atau mengaktifkan sirkulasi R5 (memulai *warmup* 60 detik) |
| `SETPH:<4.5..7.5>` | Cloud & Serial | Mengatur target pH |
| `SETTDS:<300..2500>` | Cloud & Serial | Mengatur target TDS (ppm) |
| `TEST:<1..5>` | Cloud & Serial | Uji manual relay R1–R5 selama 2 detik |
| `TEST10:<1..4>` | Cloud & Serial | Uji debit pompa dosing R1–R4 selama 10 detik |
| `CALPH7` / `CALPH4` | Cloud & Serial | Kalibrasi dua titik sensor pH (buffer 7.00 lalu 4.00) |
| `CALTDS:<100..2500>` | Cloud & Serial | Kalibrasi sensor TDS terhadap larutan standar |
| `CALPUMP:<1..4>:<1..150>` | Cloud & Serial | Menyimpan debit terukur pompa (mL per 10 detik) |
| `INFO` / `STATUS` | Serial saja | Menampilkan ringkasan heap, status kalibrasi, Quiet-Window, dan cloud |
| `QUIET:1` / `QUIET:0` | Serial saja | Mengaktifkan/menonaktifkan Quiet-Window Sampling secara runtime |
| `MLPH:<pH>:<detik>` / `MLTDS:<ppm>:<detik>` | Serial saja | Diagnostik simulasi estimasi dosing |

## Pengujian

Menjalankan seluruh unit test native C++17 (kontroler, transport HTTP, ADS1115) beserta validasi kontrak skema Firebase/JSON/pin:

```powershell
.\tests\run_tests.ps1
```

## Catatan operasional

- Dosing otomatis ditahan hingga pasangan kalibrasi pH (`CALPH7` dan `CALPH4`) serta `CALTDS` tersimpan valid di NVS dan sirkulasi R5 aktif.
- Sensor TDS Gravity SEN0244 memiliki rentang terkalibrasi 0–1000 ppm; target atau pembacaan di atas 1000 ppm menahan dosing nutrisi otomatis dengan status `TDS LIMIT`.
- DHT22 hanya mengukur kondisi udara lingkungan; kompensasi TDS menggunakan suhu acuan air tandon tetap `25.0 °C`. Gangguan DHT22 tidak memblokir pengendalian pH maupun nutrisi.
- Gunakan mode `QUIET_SAMPLE_R5 = true` apabila pompa sirkulasi 12 V berbagi catu daya yang sama dengan PCB kontroler, atau ubah ke `false` apabila suplai daya pompa terisolasi.
