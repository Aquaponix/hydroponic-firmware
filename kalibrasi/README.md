# Kalibrasi Sensor pH & TDS — Firmware Hidroponik ESP32

Folder ini berisi tiga sketch mandiri untuk **ESP32 Dev Module** yang selaras dengan PCB 100×100 mm dan firmware utama [`../HidroponikESP32_V2/HidroponikESP32_V2.ino`](../HidroponikESP32_V2/HidroponikESP32_V2.ino):

| Folder Sketch | Sensor / Tujuan | Jalur Pembacaan | Standar / Target |
| --- | --- | --- | --- |
| `ESP32_Kalibrasi_Tegangan_pH/` | Penyetelan trimpot offset modul **PH-4502C** | ADS1115 `A0` (`0x48`, divider `×1.5`) — fallback `GPIO 34` | **`V_PO = 2.500 V`** (`V_ADC = 1.667 V`) |
| `ESP32_Kalibrasi_pH/` | Kalibrasi 2 titik sensor pH ke NVS `hydro_fresh` | ADS1115 `A0` (`0x48`, divider `×1.5`) — fallback `GPIO 34` | Buffer **pH 7.00** & **pH 4.00** |
| `ESP32_Kalibrasi_TDS/` | Kalibrasi faktor K sensor TDS ke NVS `hydro_fresh` | ADS1115 `A1` (`0x48`) — fallback `GPIO 35` | Larutan **1382 ppm** (dapat diubah via `CAL:<ppm>`) |

## Keunggulan Sketch Kalibrasi

1. **Bebas glitch relay saat boot (ESP32 Arduino Core 3.x):** Semua 8 relay (`GPIO 16, 17, 18, 19, 25, 26, 27, 13`) di-pre-set ke level OFF sesuai polaritas masing-masing modul (`R1..R4` Active-LOW = `HIGH`, `R5..R8` Active-HIGH = `LOW`) melalui `gpio_set_level()` sebelum `pinMode(..., OUTPUT)`.
2. **Pembacaan ADS1115 identik dengan firmware utama:** I²C `SDA=21`, `SCL=22`, alamat `0x48`, gain `±4.096 V`, 128 SPS, dengan fallback otomatis ke ADC internal (`GPIO 34` / `GPIO 35`) jika ADS1115 belum terpasang.
3. **Kompatibel penuh dengan NVS `hydro_fresh`:** `ESP32_Kalibrasi_pH` dan `ESP32_Kalibrasi_TDS` menulis blob biner 52 byte + CRC32 yang identik dengan firmware utama tanpa menimpa setpoint, kalibrasi sensor lain, maupun kalibrasi pompa.
4. **Tanpa library eksternal:** Hanya menggunakan library bawaan paket board ESP32 (`Wire`, `Preferences`).

## Cara Penggunaan

Buka Serial Monitor di **115200 baud** dengan line ending **Newline (`\n`)**, dan pastikan **Erase All Flash Before Sketch Upload = Disabled**.

1. **Penyetelan Offset Tegangan pH (`ESP32_Kalibrasi_Tegangan_pH.ino`) — lakukan pertama kali sebelum kalibrasi buffer:**
   - Lepas probe pH dan hubungkan singkat (*short*) pin tengah soket BNC ke bodi luar BNC (atau pasang probe lalu celupkan ke buffer pH 7.00).
   - Putar **trimpot yang paling dekat dengan konektor BNC** perlahan hingga Serial Monitor menampilkan `V_PO = 2.500 V` dan status `[   PAS 2.500 V!   ]`.
2. **Kalibrasi 2 Titik pH (`ESP32_Kalibrasi_pH.ino` — opsional jika tidak memakai `CALPH7`/`CALPH4` di firmware utama):**
   - Celupkan probe ke **buffer pH 7.00**, tunggu `[STABIL]`, kirim `PH7`.
   - Bilas, celupkan ke **buffer pH 4.00**, tunggu `[STABIL]`, kirim `PH4`.
   - Ketik `HASIL` untuk memeriksa nilai `ph7V` dan `ph4V` tersimpan.
3. **Kalibrasi TDS (`ESP32_Kalibrasi_TDS.ino` — opsional jika tidak memakai `CALTDS:<ppm>` di firmware utama):**
   - Celupkan probe ke larutan standar **1382 ppm**, tunggu `[STABIL]`, kirim `CAL` atau `CAL:1382`.
   - *(Opsional)* Ubah suhu larutan uji via `TEMP:26.5` (default `25.0 °C`).
   - **Catatan saturasi SEN0244 (3,3 V):** Jika `V_TDS >= 2.28 V`, encerkan larutan 1382 ppm 1:1 dengan aquades/RO menjadi **691 ppm** lalu kirim `CAL:691`.
4. **Unggah kembali firmware utama** [`../HidroponikESP32_V2/HidroponikESP32_V2.ino`](../HidroponikESP32_V2/HidroponikESP32_V2.ino) dengan **Erase All Flash = Disabled**.
