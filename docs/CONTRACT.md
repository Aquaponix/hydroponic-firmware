# Kontrak Firebase firmware ↔ aplikasi Flutter — v1

Sumber kanonis: `firmware/docs/CONTRACT.md` di workspace Hidroponik. Dokumen ini menetapkan kontrak untuk aplikasi `iot-hidroponik-app` yang belum dibuat. Firmware menyimpan `schema_version=1`; aplikasi harus menerima key tambahan yang belum dikenal.

## `/hidroponik/telemetry`

Firmware menggunakan HTTPS **PUT** untuk mengganti satu snapshot. JSON berikut menggambarkan bentuk data, bukan data sensor yang disimulasikan oleh firmware:

```json
{
  "schema_version": 1,
  "boot_id": 123456789,
  "uptime_ms": 120000,
  "ts": 1794787200000,
  "ph": 6.02,
  "tds": 985,
  "temp": 26.4,
  "hum": 68.5,
  "ph_ok": true,
  "tds_ok": true,
  "dht_ok": true,
  "v_ph": 2.664,
  "v_tds": 2.28,
  "ph_stable": true,
  "tds_stable": true,
  "sp_ph": 6.0,
  "sp_tds": 1000,
  "r1": false,
  "r2": false,
  "r3": false,
  "r4": false,
  "r5": true,
  "pump5": true,
  "state": "OPTIMAL",
  "mix_rem_s": 0,
  "test_rem_s": 0,
  "last_dose_ms": 1200,
  "wifi": true,
  "ntp_synced": true,
  "cloud_ready": true,
  "cal_hold": false,
  "tds_range_ok": true,
  "cal_ph7_v": 2.5,
  "cal_ph4_v": 3.0,
  "cal_ph_complete": true,
  "cal_tds_k": 1.0,
  "pump_ml10_1": 20.0,
  "pump_ml10_2": 20.0,
  "pump_ml10_3": 16.0,
  "pump_ml10_4": 20.0,
  "pump_k_1": 1.0,
  "pump_k_2": 1.0,
  "pump_k_3": 1.25,
  "pump_k_4": 1.0,
  "cmd_status": "Berhasil: R5 ON; tunggu 60 detik dan sensor valid sebelum dosing",
  "last_cmd": "SETPOMPA:1",
  "cmd_seq": 4,
  "history_dropped": 0
}
```

| Key | Tipe / arti |
|---|---|
| `ph`, `tds`, `temp`, `hum` | Number; pH, ppm, °C udara, %RH. Bisa **hilang/null** jika invalid. Baca angka sebagai Dart `num`, lalu `.toDouble()` |
| `ph_ok`, `tds_ok`, `dht_ok` | Boolean kesehatan pengukuran; bukan sensor keberadaan air/flow |
| `v_ph` | Number volt **PO sensor sebelum divider**, hasil ADC ×1.5 |
| `v_tds` | Number volt ADC TDS |
| `ph_stable`, `tds_stable` | Boolean: rentang lima sampel ≤0.025 V pH / ≤0.020 V TDS; ini stabilitas tegangan, bukan jaminan probe benar |
| `sp_ph`, `sp_tds` | Number target; 4.5–7.5 / 300–2500 |
| `r1`…`r5` | Boolean output aktif yang sedang diperintahkan firmware, termasuk test. Tidak ada feedback kontak relay |
| `pump5` | Alias persis `r5`; selalu boolean |
| `state` | String pada tabel di bawah |
| `mix_rem_s`, `test_rem_s` | Integer detik tersisa, pembulatan ke atas; 0 ketika tidak mixing/test |
| `last_dose_ms` | Integer durasi otomatis terakhir **sesudah faktor pompa dan clamp**; saat B mulai berisi durasi B. Test tidak menggantinya |
| `cal_ph7_v`, `cal_ph4_v`, `cal_tds_k` | Number kalibrasi tersimpan/default; live voltage berbeda dari nilai kalibrasi |
| `cal_ph_complete` | Boolean; pasangan pH7/pH4 sudah diselesaikan. CALPH7 baru mengubahnya ke false sampai CALPH4 |
| `pump_ml10_1`…`pump_ml10_4` | Number volume tersimpan setelah clamp 1–150 mL/10 dtk, bukan sensor debit langsung |
| `pump_k_1`…`pump_k_4` | Number `clamp(20/volume, 0.25, 4)`; dimuat kembali dari volume NVS setelah restart |
| `cmd_status` | String Bahasa Indonesia ≤159 karakter; hasil perintah terakhir, termasuk gagal/reject |
| `last_cmd`, `cmd_seq` | String perintah terakhir dan integer urut lokal boot; dipakai untuk acknowledgement |
| `ts` | Integer Unix **milidetik** saat snapshot diambil, hasil NTP; tampilkan dalam zona waktu lokal pengguna |
| `boot_id`, `uptime_ms` | ID acak boot dan uptime monoton milidetik; `cmd_seq` boleh kembali 0 saat boot berubah |
| `wifi`, `ntp_synced`, `cloud_ready` | Boolean status saat pengiriman; status koneksi perlu digabung umur `ts` |
| `cal_hold`, `tds_range_ok` | Boolean hold perawatan dan validitas terhadap batas sensor 1000 ppm |
| `history_dropped` | Integer event RAM yang dibuang karena antrean penuh atau payload ditolak HTTP 400 |

Firebase menghapus properti yang diberi `null`. Karena itu grafik harus menerima **key tidak ada**, bukan memaksa semua angka tersedia. Jangan mengganti nilai invalid dengan 0 atau 25°C/60% palsu. Flag kesehatan tetap ada. Status Online ditentukan dari umur `ts` (misalnya <30 detik), bukan `wifi=true` terakhir yang bisa tertinggal ketika perangkat offline.

Tidak ada key untuk relay 6–8, tinggi air, volume tandon, flow sensor, atau suhu air. Label UI “Tandon Aman” tidak dapat disimpulkan dari data ini.

## State

| State | Perilaku |
|---|---|
| `WARMUP` | Stabilisasi awal, setelah resume, edit target, atau pemulihan sensor; otomatis belum dosing |
| `OPTIMAL` | Tidak ada koreksi yang bisa dijalankan oleh algoritma saat ini; tidak membuktikan TDS tinggi telah dikoreksi |
| `DOSE pH+` / `DOSE pH-` | Hanya pompa pH yang bersangkutan aktif |
| `DOSE A` / `GAP A-B` / `DOSE B` | Nutrisi A, jeda 2 detik tanpa dosing, nutrisi B |
| `MIX AB` / `MIX pH` | Mixing 60 detik; `mix_rem_s` menunjukkan sisa waktu |
| `TEST R1`…`TEST R5` | Manual 2 detik; `test_rem_s` |
| `TEST10 R1`…`TEST10 R4` | Manual 10 detik; `test_rem_s` |
| `SNS ERR` | Sensor air (pH/TDS) invalid atau stale; otomatis dihentikan (gangguan DHT22 udara tidak memblokir dosing air) |
| `PAUSED R5` | R5 OFF sehingga otomatis ditahan |
| `CAL HOLD` | Hold perawatan/kalibrasi; perlu resume eksplisit |
| `TDS LIMIT` | Target/bacaan melampaui spesifikasi SEN0244 1000 ppm; otomatis ditahan |
| `DOSE LIMIT` | Budget otomatis 60 detik/pompa/jam telah tercapai |

Prioritas tampilan: manual test, hold kalibrasi, R5 OFF, warmup awal, sensor error, batas TDS, lalu kontrol otomatis. Flag sensor tetap harus ditampilkan saat state lain memiliki prioritas.

## `/hidroponik/command`

Node ini adalah **satu JSON string**, bukan object dan bukan daftar command. Contoh payload Firebase:

```json
"CALPUMP:3:16"
```

| String command | Validasi dan hasil |
|---|---|
| `SETPOMPA:0` | Matikan R5, batalkan semua dosing/test yang sedang aktif |
| `SETPOMPA:1` | R5 ON, lepas hold, stabilisasi 60 detik. Ditolak bila pasangan pH masih satu titik |
| `SETPH:6.00` | Rentang 4.5–7.5; simpan NVS |
| `SETTDS:1000` | Rentang 300–2500; simpan NVS. Target >1000 diterima tetapi otomatis ditahan |
| `TEST:1`…`TEST:5` | Test persis 2 detik; tidak dikoreksi pump_k |
| `TEST10:1`…`TEST10:4` | Test persis 10 detik untuk gelas ukur; tidak dikoreksi pump_k |
| `CALPH7`, `CALPH4` | Simpan tegangan stabil dari probe, urut pH7 lalu pH4. Tetap hold sampai resume |
| `CALTDS:1382` | Larutan standar 100–2500 ppm (preset komersial 342, 500, 707, 1000, 1382, 1500 ppm); faktor yang dihasilkan harus 0.2–5.0 |
| `CALPUMP:3:16` | Volume positif; clamp 1–150 mL, K clamp 0.25–4.0, simpan NVS |

Huruf besar, tanpa spasi, maksimum 63 karakter. Angka desimal memakai titik; `NaN`, `inf`, exponent, token tambahan, tanda minus dan indeks pecahan ditolak. Kirim satu command saja; tombol Simpan Target harus mengirim SETPH, menunggu hasilnya, lalu SETTDS.

Alur aplikasi:

1. Pastikan telemetry masih segar dan `cloud_ready=true`. Simpan `boot_id` serta `cmd_seq` saat ini.
2. Gunakan **RTDB transaction** pada `/hidroponik/command`: tulis command hanya jika nilai sebelumnya null atau string kosong. Jangan menimpa command lain.
3. Perangkat mengambil string dengan ETag, mengosongkannya secara kondisional, kemudian mengirim ke Core 1.
4. **Node menjadi kosong bukan berarti perintah berhasil.** Tunggu telemetry dengan `boot_id` sama, `cmd_seq` lebih besar, dan `last_cmd` sesuai. Tampilkan `cmd_status`; awalan `Ditolak`, `Gagal` atau `Dibatalkan` adalah hasil gagal.
5. Jangan kirim command berikutnya sebelum acknowledgement. Setelah timeout, periksa status aktual; jangan retry test secara otomatis. Bila boot berubah, batalkan penantian dan baca keadaan baru.

Hanya satu panel kontrol/operator aktif dianjurkan karena satu string tidak memiliki ID command yang unik. ETag membandingkan nilai sehingga tidak menyelesaikan kasus ABA (nilai berubah lalu kembali identik), respons jaringan ambigu, atau mati daya. Mailbox yang tertinggal saat boot/Wi-Fi reconnect dikosongkan dan dilaporkan dibatalkan. Tidak ada klaim exactly-once.

Saat membuka kalibrasi sensor, aplikasi harus mengirim SETPOMPA:0 dan menunggu hasil **sebelum meminta pengguna mencelupkan probe**. Setelah selesai, tampilkan tombol eksplisit untuk mengembalikan probe dan mengaktifkan sirkulasi. TEST dosing juga meninggalkan hold agar otomatis tidak berjalan ketika selang masih di gelas ukur.

## `/hidroponik/history/<push-id>`

Firmware menggunakan **POST**, bukan PUT ke seluruh history. Satu sampel setiap **300 detik** secara default. Event dosing, kalibrasi berhasil disimpan, test, perubahan kesehatan sensor dan perubahan R5 masuk antrean segera; jaringan menentukan waktu unggah sebenarnya.

```json
{
  "ts": 1794787200000,
  "type": "dosing",
  "message": "Mulai nutrisi A",
  "event_id": "075bcd15-12",
  "ph": 6.1,
  "tds": 700,
  "temp": 26.4,
  "hum": 68.5,
  "ph_ok": true,
  "tds_ok": true,
  "dht_ok": true,
  "r1": false,
  "r2": false,
  "r3": true,
  "r4": false,
  "r5": true,
  "state": "DOSE A",
  "sp_ph": 6.0,
  "sp_tds": 1000
}
```

- `ts` adalah Unix milidetik saat event/sampel terjadi, bukan waktu upload. **Tidak mengirim history sebelum NTP sinkron**. Event yang tertunda memakai selisih uptime untuk mengembalikan waktu kejadian.
- `type` hanya `telemetry`, `dosing`, `calibration`, `test`, `error`. Perubahan R5 memakai `dosing`. Pemulihan sensor memakai `error` dengan pesan status pemulihan; kategori ini berarti perubahan kesehatan, bukan selalu kegagalan baru.
- Sampel sensor invalid hilang/null dengan flag false. Gunakan gap pada grafik, bukan garis melalui nol.
- `event_id` gabungan boot ID dan urut event; **deduplikasi berdasarkan key ini** jika POST diulang setelah respons hilang. Push-ID tetap dibuat Firebase.
- Riwayat RAM terbatas; kehilangan koneksi lama atau listrik mati dapat menghilangkan event. `history_dropped` membantu menunjukkan overflow, tetapi bukan penghitung data yang hilang ketika listrik mati.

Untuk grafik, gunakan `orderByChild('ts').startAt(startMs).endAt(endMs)`. Hitung start dari pilihan 24 jam / 7×24 jam / 30×24 jam. Rules sudah berisi `.indexOn: ["ts"]`.

Tiga puluh hari menghasilkan sekitar **8640 sampel berkala**, ditambah event. Lakukan paginasi dengan pasangan `(ts, push-id)` dan buang titik duplikat di batas halaman. Urutkan hasil menurut `ts`, jangan menurut push-ID karena upload dapat tertunda. Pilih `type=='telemetry'` untuk grafik reguler dan type lain untuk daftar log; Firebase RTDB tidak dapat menggabungkan dua orderBy pada query yang sama. Aplikasi dapat mengolah event dalam rentang yang sama dan mengurangi jumlah titik saat menggambar.

Tidak ada penghapusan otomatis history. Retensi, jika diperlukan, dikerjakan administrator/backend; akun perangkat hanya append. Waktu UTC disimpan sebagai angka dan dikonversi menjadi waktu lokal untuk tampilan.

## Akses

- Pengguna aplikasi: Firebase Google Sign-In, email verified, `/allowed_users/<uid> == true`.
- Perangkat: akun Firebase Email/Password, `/allowed_devices/<uid> == true`.
- Kedua whitelist hanya diubah Console/Admin SDK. Aplikasi boleh membaca entri whitelist UID-nya sendiri untuk layar Akses Ditolak.
- Pengguna tidak dapat mengubah telemetry/history; perangkat tidak dapat menambahkan command nonkosong atau mengubah whitelist.
- R6–R8 dan key sensor fiktif tidak tersedia pada schema dan ditolak oleh rules.
