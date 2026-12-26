# Evaluasi Modern TinyML (MLP-MPC + Online RLS) vs Fuzzy Sugeno

Dibuat otomatis oleh `ml/train_tinyml_dosing.py` pada `2026-12-26 21:24:18 WIB`.

## 1. Arsitektur On-Device TinyML ESP32
- **Model Surrogate:** Multi-Layer Perceptron (`4 → 12 → 8 → 1`, aktivasi `ReLU`, `StandardScaler`, dilatih dengan *AdamW + Cosine Annealing + Early Stopping*).
- **Ukuran Bobot (2 model pH + TDS):** `362` parameter FP32 (`~1,45 KB` Flash, `0 byte` heap, inferensi `< 0,25 ms` untuk 16 kandidat MPC di ESP32 240 MHz).
- **Optimasi Aksi:** *Uncertainty-Aware Model Predictive Control (ML-MPC)* dengan penalti *overshoot* asimetris (`6,5×`).
- **Adaptasi Online di Tandon Nyata:** *Online 1D Recursive Least Squares (RLS)* mempelajari faktor skala residu `α` tandon secara *real-time* pasca *mixing* 60 detik.

## 2. Perbandingan Model ML Modern (Holdout Test Set)

### Prediksi Respons pH (`|ΔpH|`)
| Model | Test MAE (pH) | Test RMSE (pH) | Test R² |
| --- | ---: | ---: | ---: |
| `Ridge_Linear` | `0.0315` | `0.0421` | `0.8563` |
| `GBDT_XGBoostStyle` | `0.0153` | `0.0201` | `0.9672` |
| `TinyML_MLP` | `0.0112` | `0.0143` | `0.9834` |

### Prediksi Respons TDS (`ΔTDS` ppm)
| Model | Test MAE (ppm) | Test RMSE (ppm) | Test R² |
| --- | ---: | ---: | ---: |
| `Ridge_Linear` | `1.99` | `2.47` | `0.9754` |
| `GBDT_XGBoostStyle` | `2.07` | `2.52` | `0.9745` |
| `TinyML_MLP` | `2.07` | `2.53` | `0.9743` |

## 3. Benchmark Kontrol Closed-Loop (36 Skenario Non-Linear: 8–35 L, Pompa 10–35 mL/10 dtk, Kopling AB→pH)

| Kontroler | SS Err pH | SS Err TDS (ppm) | Max OS pH | Max OS TDS (ppm) | Rata-rata Settle | Lolos Bersih (%) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Fuzzy_Sugeno` | `0.272` | `46.9` | `0.000` | `0.0` | `32.6` siklus | `72.2%` |
| `PI_Controller` | `0.246` | `45.4` | `0.000` | `0.0` | `30.5` siklus | `77.8%` |
| `GBDT_Static_MPC` | `0.173` | `39.1` | `0.124` | `41.2` | `22.4` siklus | `86.1%` |
| `TinyML_MLP_Static` | `0.177` | `40.1` | `0.291` | `0.0` | `21.4` siklus | `80.6%` |
| `TinyML_MLP_MPC_RLS` | `0.176` | `39.7` | `0.186` | `1.6` | `21.2` siklus | `86.1%` |

## 4. Validasi pada Log Real Firebase RTDB (`33` Siklus Bersih)

| Kanal | Jumlah Siklus | Zero-Shot TinyML MAE | Setelah Adaptasi Online RLS MAE | Faktor α Terpelajari |
| --- | ---: | ---: | ---: | ---: |
| `ph_up` | `15` | `0.3467` | `0.3210` | `2.977×` |
| `ph_down` | `11` | `0.2890` | `0.3018` | `1.632×` |
| `tds_ab` | `7` | `103.3613` | `90.6005` | `2.133×` |
