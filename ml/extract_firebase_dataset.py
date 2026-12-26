"""Extract clean real-hardware dosing events from Firebase RTDB /hidroponik/history.

Pairs each uninterrupted dosing cycle:
  - pH Up   : 'Mulai pH Up'   -> 'Dosing pH selesai; mixing 60 detik' -> post-mix reading (>= 55s later)
  - pH Down : 'Mulai pH Down' -> 'Dosing pH selesai; mixing 60 detik' -> post-mix reading (>= 55s later)
  - AB Mix  : 'Mulai nutrisi A' -> ... -> 'Dosing AB selesai; mixing 60 detik' -> post-mix reading (>= 55s later)

Filters out sensor faults, manual R5 interruptions, reboots, and TDS-saturation/ground-loop anomalies
so the resulting CSV is a clean, reproducible real-world evaluation & fine-tuning dataset.
"""

import argparse
import csv
import json
from dataclasses import asdict, dataclass
from datetime import datetime, timezone, timedelta
from pathlib import Path

WIB = timezone(timedelta(hours=7))


@dataclass(frozen=True)
class DosingSample:
    channel: str          # ph_up | ph_down | tds_ab
    start_time_wib: str
    after_time_wib: str
    duration_s: float     # Measured relay ON duration (seconds)
    mix_wait_s: float     # Time from dose end to post-mix observation
    before_ph: float
    before_tds: float
    after_ph: float
    after_tds: float
    delta_ph: float
    delta_tds: float
    sp_ph: float
    sp_tds: float
    anomaly_flag: str     # "" if clean, otherwise reason filtered out


def iso_wib(ts_ms: int) -> str:
    return datetime.fromtimestamp(ts_ms / 1000.0, tz=WIB).strftime("%Y-%m-%d %H:%M:%S")


def load_rows(json_path: Path):
    raw = json.loads(json_path.read_text(encoding="utf-8"))
    rows = []
    for key, val in raw.items():
        if not isinstance(val, dict) or not isinstance(val.get("ts"), (int, float)):
            continue
        row = dict(val)
        row["_key"] = key
        rows.append(row)
    rows.sort(key=lambda r: (r["ts"], r["_key"]))
    # Deduplicate by event_id if present
    seen = set()
    unique = []
    for r in rows:
        eid = r.get("event_id") or r["_key"]
        if eid in seen:
            continue
        seen.add(eid)
        unique.append(r)
    return unique


def valid_water(r) -> bool:
    return (
        r.get("ph_ok") is True
        and r.get("tds_ok") is True
        and isinstance(r.get("ph"), (int, float))
        and isinstance(r.get("tds"), (int, float))
        and 1.0 <= r["ph"] <= 13.0
        and 20.0 <= r["tds"] <= 4000.0
    )


def extract_samples(rows):
    samples = []
    n = len(rows)
    i = 0
    while i < n:
        r = rows[i]
        msg = str(r.get("message", ""))
        ch = None
        end_msg = None
        if msg == "Mulai pH Up":
            ch, end_msg = "ph_up", "Dosing pH selesai; mixing 60 detik"
        elif msg == "Mulai pH Down":
            ch, end_msg = "ph_down", "Dosing pH selesai; mixing 60 detik"
        elif msg == "Mulai nutrisi A":
            ch, end_msg = "tds_ab", "Dosing AB selesai; mixing 60 detik"
        else:
            i += 1
            continue

        if not valid_water(r):
            i += 1
            continue

        # Locate matching end-of-dose event within 20s
        end_idx = None
        dur_s = None
        if ch == "tds_ab":
            # Sum A + B relay active times via timestamps: A start -> GAP A-B, B start -> MIX AB
            gap_ts = None
            b_start_ts = None
            for j in range(i + 1, min(i + 8, n)):
                dt = (rows[j]["ts"] - r["ts"]) / 1000.0
                if dt > 25.0:
                    break
                m = str(rows[j].get("message", ""))
                if m == "Nutrisi A selesai; jeda A-B":
                    gap_ts = rows[j]["ts"]
                elif m == "Mulai nutrisi B":
                    b_start_ts = rows[j]["ts"]
                elif m == end_msg:
                    end_idx = j
                    if gap_ts is not None and b_start_ts is not None:
                        a_s = max(0.1, (gap_ts - r["ts"]) / 1000.0)
                        b_s = max(0.1, (rows[j]["ts"] - b_start_ts) / 1000.0)
                        dur_s = 0.5 * (a_s + b_s)
                    else:
                        dur_s = max(0.2, (rows[j]["ts"] - r["ts"]) / 1000.0 / 2.0)
                    break
        else:
            for j in range(i + 1, min(i + 5, n)):
                dt = (rows[j]["ts"] - r["ts"]) / 1000.0
                if dt > 12.0:
                    break
                if str(rows[j].get("message", "")) == end_msg:
                    end_idx = j
                    dur_s = max(0.1, (rows[j]["ts"] - r["ts"]) / 1000.0)
                    break

        if end_idx is None or dur_s is None:
            i += 1
            continue

        end_row = rows[end_idx]
        # Find first valid post-mix observation between 55s and 360s after dose end
        # without any intervening R5 OFF, calibration, test, reboot, or another dose.
        after_row = None
        interrupted = False
        for k in range(end_idx + 1, n):
            wait_s = (rows[k]["ts"] - end_row["ts"]) / 1000.0
            if wait_s > 360.0:
                break
            m = str(rows[k].get("message", ""))
            st = str(rows[k].get("state", ""))
            if (
                "Sirkulasi R5 OFF" in m
                or "Perawatan:" in m
                or "Uji " in m
                or "Sensor pH:ERR TDS:ERR" in m
                or st in ("PAUSED R5", "CAL HOLD")
            ):
                interrupted = True
                break
            if wait_s < 55.0:
                if m.startswith("Mulai "):
                    interrupted = True
                    break
                continue
            if valid_water(rows[k]):
                after_row = rows[k]
                break

        if after_row is None or interrupted:
            i = end_idx + 1
            continue

        b_ph = float(r["ph"])
        b_tds = float(r["tds"])
        a_ph = float(after_row["ph"])
        a_tds = float(after_row["tds"])
        d_ph = a_ph - b_ph
        d_tds = a_tds - b_tds
        wait_s = (after_row["ts"] - end_row["ts"]) / 1000.0

        # Flag physically anomalous events (dry bench tests, SEN0244 rail saturation, or ground-loop runaway)
        anomaly = ""
        if b_tds >= 1850.0 or a_tds >= 1850.0:
            anomaly = "tds_sensor_saturated"
        elif ch == "tds_ab" and dur_s >= 1.0 and abs(d_tds) < 5.0:
            anomaly = "bench_dry_pump"
        elif ch == "tds_ab" and d_tds < -15.0:
            anomaly = "dilution_or_sensor_jump"
        elif ch == "ph_down" and (d_tds >= 65.0 or (b_tds >= 1200.0 and d_ph > -0.25)):
            anomaly = "ground_loop_runaway"
        elif abs(d_ph) > 2.0 or abs(d_tds) > 450.0:
            anomaly = "extreme_jump_outlier"
        elif dur_s > 7.5:
            anomaly = "duration_outlier"

        samples.append(
            DosingSample(
                channel=ch,
                start_time_wib=iso_wib(int(r["ts"])),
                after_time_wib=iso_wib(int(after_row["ts"])),
                duration_s=round(dur_s, 3),
                mix_wait_s=round(wait_s, 1),
                before_ph=round(b_ph, 4),
                before_tds=round(b_tds, 2),
                after_ph=round(a_ph, 4),
                after_tds=round(a_tds, 2),
                delta_ph=round(d_ph, 4),
                delta_tds=round(d_tds, 2),
                sp_ph=round(float(r.get("sp_ph", 6.0)), 2),
                sp_tds=round(float(r.get("sp_tds", 1000.0)), 1),
                anomaly_flag=anomaly,
            )
        )
        i = end_idx + 1
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--input",
        type=Path,
        default=Path(__file__).resolve().parent / "firebase_history_snapshot.json",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=Path(__file__).resolve().parent / "firebase_dosing_events.csv",
    )
    args = parser.parse_args()
    rows = load_rows(args.input)
    samples = extract_samples(rows)

    with args.output.open("w", newline="", encoding="utf-8") as f:
        fields = list(DosingSample.__dataclass_fields__.keys())
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for s in samples:
            w.writerow(asdict(s))

    clean = [s for s in samples if not s.anomaly_flag]
    anomalies = [s for s in samples if s.anomaly_flag]
    print(f"Total history rows parsed: {len(rows)}")
    print(f"Extracted dosing cycles  : {len(samples)} (clean={len(clean)}, filtered_anomalies={len(anomalies)})")
    for ch in ("ph_up", "ph_down", "tds_ab"):
        c_list = [s for s in clean if s.channel == ch]
        a_list = [s for s in anomalies if s.channel == ch]
        if c_list:
            avg_dph = sum(s.delta_ph for s in c_list) / len(c_list)
            avg_dtds = sum(s.delta_tds for s in c_list) / len(c_list)
            avg_dur = sum(s.duration_s for s in c_list) / len(c_list)
            print(
                f"  {ch:8s}: clean={len(c_list):3d}, anom={len(a_list):3d} | "
                f"avg dur={avg_dur:.2f}s, avg dPh={avg_dph:+.3f}, avg dTDS={avg_dtds:+.1f} ppm"
            )
        else:
            print(f"  {ch:8s}: clean=  0, anom={len(a_list):3d}")


if __name__ == "__main__":
    main()
