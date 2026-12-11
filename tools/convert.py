#!/usr/bin/env python3
"""Convert PhysioNet/CinC Challenge 2015 WFDB records into SecondLook .slr files."""

from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from pathlib import Path
import struct
import sys

import numpy as np
import wfdb

SLR_MAGIC = b"SLR1"
SLR_VERSION = 1
SLR_HEADER_STRUCT = struct.Struct("<4sHHIIIBB2s")  # 24 bytes
SLR_CHAN_STRUCT = struct.Struct("<8sB3sff")        # 20 bytes

ALARM_TYPE_MAP = {
    "Asystole": 1,
    "Bradycardia": 2,
    "Tachycardia": 3,
    "Ventricular_Tachycardia": 4,
    "Ventricular_Flutter_Fib": 5,
}
ALARM_CODE_SHORT = {1: "ASY", 2: "EBR", 3: "ETC", 4: "VTA", 5: "VFB"}
ALARM_CODE_NAME = {v: k for k, v in ALARM_TYPE_MAP.items()}

CH_OTHER = 0
CH_ECG = 1
CH_PPG = 2
CH_ABP = 3
CH_KIND_NAME = {CH_OTHER: "OTHER", CH_ECG: "ECG", CH_PPG: "PPG", CH_ABP: "ABP"}

ECG_NAMES = {
    "I", "II", "III", "AVR", "AVL", "AVF",
    "V", "V1", "V2", "V3", "V4", "V5", "V6",
    "MCL", "MCL1", "MCL2", "MCL3", "MCL4", "MCL5", "MCL6",
}
PPG_NAMES = {"PLETH", "PPG"}
ABP_NAMES = {"ABP", "ART"}
KNOWN_OTHER_NAMES = {"RESP", "CVP", "PAP"}


def classify_channel(name: str) -> int:
    key = name.strip().upper()
    if key in ECG_NAMES or key.startswith("ECG"):
        return CH_ECG
    if key in PPG_NAMES:
        return CH_PPG
    if key in ABP_NAMES:
        return CH_ABP
    if key not in KNOWN_OTHER_NAMES:
        print(f"[convert] Warning: unrecognized channel '{name}', mapping to OTHER", file=sys.stderr)
    return CH_OTHER


def load_alarms(raw_dir: Path) -> list[tuple[str, str, int]]:
    alarms_path = raw_dir / "ALARMS"
    records_path = raw_dir / "RECORDS"
    records = [line.strip() for line in records_path.read_text().splitlines() if line.strip()]
    rows: list[tuple[str, str, int]] = []
    for line in alarms_path.read_text().splitlines():
        line = line.strip()
        if not line:
            continue
        rec, alarm_str, label_str = line.split(",")
        rows.append((rec, alarm_str, int(label_str)))
    if [r[0] for r in rows] != records:
        raise ValueError("ALARMS order/set does not match RECORDS")
    return rows


def inspect_raw(raw_dir: Path) -> None:
    rows = load_alarms(raw_dir)
    chan_names: Counter[str] = Counter()
    fs_counts: Counter[int] = Counter()
    nsamp_counts: Counter[int] = Counter()
    type_counts: dict[str, Counter[str]] = defaultdict(Counter)
    zero_gains = 0
    nan_samples = 0

    for rec, alarm_str, label in rows:
        rec_path = str(raw_dir / rec)
        r_phys = wfdb.read_record(rec_path, layout="uniform", kind="physical")
        hdr = r_phys.source_header
        fs_counts[int(hdr.fs)] += 1
        nsamp_counts[int(hdr.n_frames)] += 1
        for sig in hdr.signals:
            chan_names[sig.name] += 1
            if sig.adc_gain == 0:
                zero_gains += 1
        nan_samples += int(np.isnan(r_phys.signals.values).sum())
        type_counts[alarm_str]["true" if label == 1 else "false"] += 1
        type_counts[alarm_str]["realtime" if rec.endswith("s") else "retrospective"] += 1

    print(f"Total records: {len(rows)}")
    print(f"Sampling frequencies: {dict(fs_counts)}")
    print(f"Sample lengths: {dict(sorted(nsamp_counts.items()))}")
    print(f"Zero adc_gain count: {zero_gains}")
    print(f"Total NaN samples: {nan_samples}")
    print("Channel occurrences:")
    for name, count in sorted(chan_names.items()):
        print(f"  {name:8s} ({CH_KIND_NAME[classify_channel(name)]:5s}): {count}")
    print("\nAlarm breakdown:")
    print(f"{'Type':25s} {'Code':4s} {'True':>5s} {'False':>6s} {'Total':>6s} {'...s':>6s} {'...l':>6s}")
    for alarm_str in sorted(ALARM_TYPE_MAP, key=ALARM_TYPE_MAP.get):
        c = type_counts[alarm_str]
        tot = c["true"] + c["false"]
        print(
            f"{alarm_str:25s} {ALARM_CODE_SHORT[ALARM_TYPE_MAP[alarm_str]]:4s} "
            f"{c['true']:5d} {c['false']:6d} {tot:6d} {c['realtime']:6d} {c['retrospective']:6d}"
        )


def convert_all(raw_dir: Path, slr_dir: Path) -> None:
    rows = load_alarms(raw_dir)
    slr_dir.mkdir(parents=True, exist_ok=True)
    clamped_count = 0
    nan_count = 0

    for rec, alarm_str, label in rows:
        rec_path = str(raw_dir / rec)
        r_d = wfdb.read_record(rec_path, layout="uniform", kind="digital")
        r_p = wfdb.read_record(rec_path, layout="uniform", kind="physical")
        hdr = r_d.source_header

        fs = int(hdr.fs)
        nsamples = int(hdr.n_frames)
        nchan = int(hdr.n_signals)
        if fs != 250:
            raise ValueError(f"{rec}: unexpected fs={fs}")
        if not (1 <= nchan <= 8):
            raise ValueError(f"{rec}: unexpected nchan={nchan}")
        alarm_sample = 300 * fs  # 5:00 = 75000
        if nsamples < alarm_sample:
            raise ValueError(f"{rec}: nsamples={nsamples} < alarm_sample={alarm_sample}")

        d_sig = r_d.signals.values
        p_sig = r_p.signals.values
        if d_sig.shape != (nsamples, nchan) or p_sig.shape != (nsamples, nchan):
            raise ValueError(f"{rec}: signal shape mismatch")

        nan_mask = np.isnan(p_sig)
        # Verify valid samples follow physical == (d_signal - baseline) / adc_gain
        out_samples = np.empty((nsamples, nchan), dtype=np.int16)
        chan_headers = bytearray()

        for c in range(nchan):
            sig = hdr.signals[c]
            name = sig.name
            kind = classify_channel(name)
            gain = float(sig.adc_gain)
            base = float(sig.baseline)
            if gain <= 0.0:
                raise ValueError(f"{rec} ch {name}: non-positive gain {gain}")

            col_d = d_sig[:, c].astype(np.int64)
            col_nan = nan_mask[:, c]
            valid = ~col_nan
            if valid.any():
                # Clamp valid ADC counts away from INT16_MIN sentinel (-32768)
                clamped_low = valid & (col_d <= -32768)
                clamped_high = valid & (col_d > 32767)
                if clamped_low.any():
                    clamped_count += int(clamped_low.sum())
                    col_d[clamped_low] = -32767
                if clamped_high.any():
                    clamped_count += int(clamped_high.sum())
                    col_d[clamped_high] = 32767

                # Cross-check physical reconstruction
                recon = (col_d[valid].astype(np.float64) - base) / gain
                max_err = float(np.max(np.abs(recon - p_sig[valid, c])))
                if max_err > 1e-2 and not clamped_low.any() and not clamped_high.any():
                    raise ValueError(f"{rec} ch {name}: physical reconstruction error {max_err}")

            if col_nan.any():
                nan_count += int(col_nan.sum())
                col_d[col_nan] = -32768

            out_samples[:, c] = col_d.astype(np.int16)

            name_bytes = name.encode("ascii", errors="strict")[:8].ljust(8, b"\x00")
            chan_headers.extend(SLR_CHAN_STRUCT.pack(name_bytes, kind, b"\x00\x00\x00", gain, base))

        alarm_code = ALARM_TYPE_MAP[alarm_str]
        header = SLR_HEADER_STRUCT.pack(
            SLR_MAGIC,
            SLR_VERSION,
            nchan,
            fs,
            nsamples,
            alarm_sample,
            alarm_code,
            label,
            b"\x00\x00",
        )

        out_path = slr_dir / f"{rec}.slr"
        tmp_path = slr_dir / f".{rec}.slr.tmp"
        with open(tmp_path, "wb") as f:
            f.write(header)
            f.write(chan_headers)
            f.write(np.ascontiguousarray(out_samples, dtype="<i2").tobytes())
        tmp_path.replace(out_path)

    print(
        f"[convert] Wrote {len(rows)} .slr files to {slr_dir} "
        f"(missing/NaN samples={nan_count}, clamped valid samples={clamped_count})."
    )


def check_slr(raw_dir: Path, slr_dir: Path) -> None:
    rows = load_alarms(raw_dir)
    counts: dict[int, list[int]] = {c: [0, 0, 0, 0] for c in range(1, 6)}  # true, false, s, l
    chan_summary: Counter[tuple[str, str]] = Counter()
    total_nan = 0

    for rec, alarm_str, expected_label in rows:
        slr_path = slr_dir / f"{rec}.slr"
        if not slr_path.is_file():
            raise FileNotFoundError(f"Missing converted file: {slr_path}")
        blob = slr_path.read_bytes()
        if len(blob) < SLR_HEADER_STRUCT.size:
            raise ValueError(f"{slr_path}: truncated header")

        magic, version, nchan, fs, nsamples, alarm_sample, alarm_type, label, reserved = (
            SLR_HEADER_STRUCT.unpack_from(blob, 0)
        )
        assert magic == SLR_MAGIC, f"{rec}: bad magic {magic!r}"
        assert version == SLR_VERSION, f"{rec}: bad version {version}"
        assert 1 <= nchan <= 8, f"{rec}: bad nchan {nchan}"
        assert fs == 250, f"{rec}: bad fs {fs}"
        assert alarm_sample == 75000, f"{rec}: bad alarm_sample {alarm_sample}"
        assert nsamples >= alarm_sample, f"{rec}: nsamples {nsamples} < alarm_sample"
        assert alarm_type == ALARM_TYPE_MAP[alarm_str], f"{rec}: alarm_type mismatch"
        assert label == expected_label, f"{rec}: label mismatch"
        assert reserved == b"\x00\x00", f"{rec}: non-zero reserved"

        expected_size = SLR_HEADER_STRUCT.size + nchan * SLR_CHAN_STRUCT.size + 2 * nsamples * nchan
        assert len(blob) == expected_size, f"{rec}: size {len(blob)} != {expected_size}"

        offset = SLR_HEADER_STRUCT.size
        for _ in range(nchan):
            raw_name, kind, pad, gain, base = SLR_CHAN_STRUCT.unpack_from(blob, offset)
            offset += SLR_CHAN_STRUCT.size
            assert pad == b"\x00\x00\x00"
            assert gain > 0.0 and np.isfinite(gain) and np.isfinite(base)
            ch_name = raw_name.split(b"\x00", 1)[0].decode("ascii")
            chan_summary[(ch_name, CH_KIND_NAME[kind])] += 1

        samples = np.frombuffer(blob, dtype="<i2", offset=offset)
        total_nan += int(np.sum(samples == -32768))

        slot = counts[alarm_type]
        if label == 1:
            slot[0] += 1
        else:
            slot[1] += 1
        if rec.endswith("s"):
            slot[2] += 1
        elif rec.endswith("l"):
            slot[3] += 1

    print(f"Verified {len(rows)} .slr files (total INT16_MIN missing samples = {total_nan}):\n")
    print(f"{'Alarm Type':25s} | {'Code':4s} | {'True':>5s} | {'False':>5s} | {'Total':>5s} | {'...s':>5s} | {'...l':>5s}")
    print("-" * 74)
    tot_t = tot_f = tot_s = tot_l = 0
    for code in range(1, 6):
        t, f, s, l = counts[code]
        tot_t += t
        tot_f += f
        tot_s += s
        tot_l += l
        print(f"{ALARM_CODE_NAME[code]:25s} | {ALARM_CODE_SHORT[code]:4s} | {t:5d} | {f:5d} | {t+f:5d} | {s:5d} | {l:5d}")
    print("-" * 74)
    print(f"{'Total':25s} | {'ALL':4s} | {tot_t:5d} | {tot_f:5d} | {tot_t+tot_f:5d} | {tot_s:5d} | {tot_l:5d}")
    assert tot_t + tot_f == 750


def main() -> None:
    root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="Convert PhysioNet 2015 WFDB records to .slr")
    parser.add_argument("--raw-dir", type=Path, default=root / "data" / "raw")
    parser.add_argument("--slr-dir", type=Path, default=root / "data" / "slr")
    parser.add_argument("--inspect", action="store_true", help="Inspect raw WFDB headers and ALARMS")
    parser.add_argument("--check", action="store_true", help="Verify all .slr files against ALARMS")
    args = parser.parse_args()

    if args.inspect:
        inspect_raw(args.raw_dir)
        return
    if args.check:
        check_slr(args.raw_dir, args.slr_dir)
        return
    convert_all(args.raw_dir, args.slr_dir)


if __name__ == "__main__":
    main()
