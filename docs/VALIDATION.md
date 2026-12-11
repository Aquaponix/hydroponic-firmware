# Verifikasi firmware — 2026-11-16

## Pembaruan ADS1115 — 2026-11-24

Build penuh untuk **ESP32 Dev Module** dengan Arduino ESP32 Core **3.3.12** lulus. Sketch menggunakan 1.145.186 byte flash dan 122.492 byte RAM global. Buffer request autentikasi dan telemetri Firebase dipakai bergantian agar muat di DRAM, dengan batas payload JSON yang sama.

Tes lokal mencakup pemilihan kanal A0/A1, median, timeout, pembacaan I²C gagal, serta alamat alternatif `0x49` pada bus simulasi. Tes kontrol, HTTP, dan kontrak Firebase juga lulus. Uji fisik ADS1115, kalibrasi dengan probe, dan upload ke board belum dilakukan.

## Sudah dijalankan

- **Tes native model/controller:** parser command valid/invalid, kalibrasi dua titik termasuk offset yang melewati default, clamp pompa, fuzzy endpoint/arah tren, warmup, R5 OFF, A→gap→B, cooldown, sensor invalid/stale, manual test, hold kalibrasi, kegagalan persistence, budget per jam, uptime melintasi 32-bit, dan 50.000 langkah input acak dengan invariant maksimal satu relay dosing aktif.
- **16 tes transport HTTP:** Content-Length, chunked, ETag, conditional PUT header, 204, 412, overflow, truncation, chunk rusak, encoding tak didukung, body sampai koneksi ditutup, timeout, koneksi gagal, dan write gagal. Socket/TLS pada tes ini menggunakan fake stream; handshake TLS nyata tidak diuji.
- **Tes kontrak statis:** key serializer cocok dengan rules dan contoh dokumentasi; 48 field telemetry, 19 field history; indeks `ts`; tidak ada payload spare relay; dokumentasi lengkap pin fisik 1–38 dan urutan GPIO relay sesuai kesepakatan PCB.
- **Pemeriksaan sintaks dan deklarasi API seluruh 7 unit kompilasi**, menggunakan Clang dengan header asli Arduino ESP32 **3.3.12**, ArduinoJson **7.4.3**, DHT **1.4.7**, Adafruit Unified Sensor **1.1.15**. Pemeriksaan dilakukan tanpa menghasilkan kode Xtensa; bukan pengganti build/link board.

Hasil angka terakhir berada di [`../tests/last-run.txt`](../tests/last-run.txt). Tes native mengeksekusi `model.cpp`, `controller.cpp`, dan `https.cpp` yang sama dengan firmware. Pada mesin ini digunakan Clang Windows dengan deklarasi CRT minimum dari build harness lokal; kode kontrol tidak diganti dengan model Python/JavaScript.

## Build board terhambat lingkungan

Percobaan `arduino-cli compile` menggunakan toolchain ESP32 yang terpasang gagal **sebelum compiler membaca source**. Windows gagal memulai executable `xtensa-esp32-elf-g++.exe`:

```text
Illegal System DLL Relocation
The system DLL ... was relocated in memory. The application will not run properly.
```

Menjalankan compiler tersebut dengan `--version` juga gagal. Maka **belum ada klaim build/link ESP32 berhasil, ukuran flash/RAM hasil linker, binary produksi, atau keberhasilan upload**. Jalankan Verify di Arduino IDE dengan toolchain Windows yang berfungsi, menggunakan versi dan pilihan board di README. Jika error launcher yang sama terjadi, perbaiki/reinstal paket board/toolchain melalui Arduino IDE pada host sebelum menguji source.

## Belum diuji langsung

- Security Rules pada Firebase Emulator/server. File sudah lolos parse JSON dan kesesuaian key, tetapi itu tidak membuktikan seluruh evaluasi izin server.
- Login/refresh token Firebase, sertifikat server, conditional clear dengan beberapa klien, dan POST history ke proyek nyata. Kredensial sengaja kosong.
- GPIO, karakteristik relay, timing fisik, kalibrasi probe, LCD, NVS nyata lintas pemadaman, kestabilan heap/stack jangka panjang, dan volume dosing pada tandon nyata.

## Menjalankan ulang tes

Dengan compiler C++17 native yang tersedia, dari folder `firmware`:

```powershell
.\tests\run_tests.ps1 -Compiler g++
node .\tests\contract_test.mjs
```

Pada Linux/macOS:

```sh
mkdir -p .build/tests
c++ -std=c++17 -Wall -Wextra -Werror -IHidroponikESP32 HidroponikESP32/model.cpp HidroponikESP32/controller.cpp HidroponikESP32/fuzzy.cpp HidroponikESP32/dosing_diagnostics.cpp tests/controller_test.cpp -o .build/tests/controller_test
.build/tests/controller_test
c++ -std=c++17 -Wall -Wextra -Itests/stubs -IHidroponikESP32 HidroponikESP32/https.cpp tests/https_test.cpp -o .build/tests/https_test
.build/tests/https_test
node tests/contract_test.mjs
```

## Pemeriksaan bench sebelum dosing tanaman

1. Mulai dengan keluaran dosing ke gelas ukur berisi air uji. Setelah boot, pastikan semua relay termasuk R6–R8 OFF. Cocokkan konektor J5/J11 dan level active LOW.
2. Jalankan TEST tiap kanal. Ukur lama nyala dan pastikan hanya kanal terpilih yang bekerja; TEST R5 kembali ke status sebelum test. Pastikan TEST10 tepat sekitar 10 detik sesuai resolusi task dan latensi driver.
3. Jalankan TEST10, putus Wi-Fi, dan pastikan pompa tetap berhenti pada deadline lokal. Kirim SETPOMPA:0 melalui Serial saat test untuk memeriksa pembatalan segera pada siklus kontrol berikutnya.
4. Matikan R5 sebelum memindahkan probe. Kalibrasikan pH7/pH4/TDS, tunggu acknowledgement NVS, reboot dan periksa kalibrasi tersimpan. R5 tetap OFF setelah reboot. Reboot di antara CALPH7 dan CALPH4 harus mempertahankan larangan resume sampai CALPH4 lengkap.
5. Verifikasi `SNS ERR` saat pembacaan tidak valid/stale. Melepas sensor analog tidak selalu menghasilkan tegangan invalid karena pin dapat mengambang; pengujian ini harus memperhatikan nilai nyata, bukan menganggap flag pasti mendeteksi putus kabel.
6. Periksa urutan A→OFF→B dan mixing. Ubah hasil kalibrasi A/B agar faktor berbeda, lalu bandingkan durasi/volume dan batas clamp. Tentukan tuning terhadap volume tandon serta konsentrasi larutan sebelum penggunaan otomatis.
7. Dengan Firebase siap, uji akun Google allowed dan denied, akun perangkat allowed dan dicabut; pastikan pengguna tidak dapat menulis telemetry/history/whitelist dan perangkat tidak dapat membuat command nonkosong.
8. Uji command baru yang tiba ketika conditional clear berlangsung: HTTP 412 harus mempertahankan command baru. Pastikan app menunggu acknowledgement, menolak overwrite mailbox, dan tidak me-retry test otomatis.
9. Blokir NTP saat boot: tidak boleh ada telemetry/history bertanggal 1970. Pulihkan NTP, periksa `ts` milidetik, snapshot segar, dan event yang tertunda. Saat Wi-Fi reconnect, command tertinggal harus dibatalkan.
10. Uji operasi lama dengan Wi-Fi putus/tersambung dan pantau log drop history. Konfirmasikan bahwa banner Online ditentukan umur timestamp, dan batas sensor 1000 ppm ditampilkan oleh aplikasi.
