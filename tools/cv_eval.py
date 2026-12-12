#!/usr/bin/env python3
"""5-fold stratified cross-validation over the C host verifier (host/sleval_host)."""

from __future__ import annotations

import argparse
from collections import defaultdict
import csv
import itertools
from pathlib import Path
import random
import subprocess
import tempfile


SQI_GRID = [0.65, 0.72, 0.78, 0.85, 0.90]
EBR_GRID = [45.0, 50.0, 55.0, 60.0]
ETC_GRID = [105.0, 115.0, 130.0]
ALARM_ORDER = ["ASY", "EBR", "ETC", "VTA", "VFB"]


def score_rows(rows: list[dict[str, str]]) -> dict[str, dict[str, int]]:
    counts = {t: {"tp": 0, "fn": 0, "fp": 0, "tn": 0} for t in ALARM_ORDER + ["ALL"]}
    for r in rows:
        t = r["type"]
        is_true = r["label"] == "1"
        sounded = r["verdict"] == "CONFIRMED"
        bucket = "tp" if (is_true and sounded) else (
            "fn" if (is_true and not sounded) else ("fp" if sounded else "tn")
        )
        counts[t][bucket] += 1
        counts["ALL"][bucket] += 1
    return counts


def challenge_score(c: dict[str, int]) -> float:
    denom = c["tp"] + c["tn"] + c["fp"] + 5 * c["fn"]
    return (100.0 * (c["tp"] + c["tn"]) / denom) if denom > 0 else 0.0


def run_host(host_bin: Path, slr_files: list[Path], sqi: float, ebr: float, etc: float) -> dict[str, dict[str, str]]:
    with tempfile.NamedTemporaryFile("w", suffix=".params", delete=False) as tf:
        tf.write(f"sqi_good={sqi:.4f}\nebr_ok={ebr:.2f}\netc_ok={etc:.2f}\n")
        pfile = Path(tf.name)
    try:
        cmd = [str(host_bin), "--params", str(pfile)] + [str(p) for p in slr_files]
        proc = subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    finally:
        pfile.unlink(missing_ok=True)
    rows = list(csv.DictReader(proc.stdout.splitlines()))
    return {r["record"]: r for r in rows}


def make_stratified_folds(records: list[tuple[str, str, str]], seed: int = 2015, k: int = 5) -> list[set[str]]:
    rng = random.Random(seed)
    strata: dict[tuple[str, str], list[str]] = defaultdict(list)
    for rec, atype, lbl in records:
        strata[(atype, lbl)].append(rec)

    folds: list[set[str]] = [set() for _ in range(k)]
    fold_idx = 0
    for key in sorted(strata):
        items = list(strata[key])
        rng.shuffle(items)
        for rec in items:
            folds[fold_idx % k].add(rec)
            fold_idx += 1
    return folds


def main() -> None:
    root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="5-fold CV tuner over sleval_host")
    parser.add_argument("--host-bin", type=Path, default=root / "build" / "sleval_host")
    parser.add_argument("--slr-dir", type=Path, default=root / "data" / "slr")
    parser.add_argument("--seed", type=int, default=2015)
    parser.add_argument("--out-csv", type=Path, default=root / "build" / "cv_pooled.csv")
    args = parser.parse_args()

    slr_files = sorted(args.slr_dir.glob("*.slr"))
    if len(slr_files) != 750:
        raise RuntimeError(f"Expected 750 .slr files in {args.slr_dir}, found {len(slr_files)}")

    combos = list(itertools.product(SQI_GRID, EBR_GRID, ETC_GRID))
    assert len(combos) <= 60, f"Grid too large: {len(combos)}"
    print(f"[cv_eval] Evaluating {len(combos)} parameter combos across {len(slr_files)} records...")

    cache: dict[tuple[float, float, float], dict[str, dict[str, str]]] = {}
    for idx, (sqi, ebr, etc) in enumerate(combos, 1):
        cache[(sqi, ebr, etc)] = run_host(args.host_bin, slr_files, sqi, ebr, etc)
        if idx % 15 == 0 or idx == len(combos):
            print(f"[cv_eval] {idx}/{len(combos)} combos complete", flush=True)

    base_rows = cache[combos[0]]
    meta = sorted((rec, row["type"], row["label"]) for rec, row in base_rows.items())
    folds = make_stratified_folds(meta, seed=args.seed, k=5)

    pooled_rows: list[dict[str, str]] = []
    chosen_params: list[tuple[float, float, float]] = []

    print("\n=== Per-Fold Selection (train=4 folds -> eval=held-out fold) ===")
    for f_idx in range(5):
        val_set = folds[f_idx]
        train_set = {rec for rec, _, _ in meta if rec not in val_set}

        best_combo = None
        best_key = None
        for combo in combos:
            rows_map = cache[combo]
            tr_rows = [rows_map[r] for r in train_set]
            c = score_rows(tr_rows)["ALL"]
            sc = challenge_score(c)
            # Minimize FN first, then maximize TN, then maximize challenge score
            key = (c["fn"], -c["tn"], -sc)
            if best_key is None or key < best_key:
                best_key = key
                best_combo = combo

        assert best_combo is not None
        chosen_params.append(best_combo)
        val_rows = [cache[best_combo][r] for r in sorted(val_set)]
        pooled_rows.extend(val_rows)
        vc = score_rows(val_rows)["ALL"]
        print(
            f"Fold {f_idx}: n={len(val_rows)} selected=(sqi={best_combo[0]:.2f}, "
            f"ebr={best_combo[1]:.1f}, etc={best_combo[2]:.1f}) -> "
            f"TP={vc['tp']} FN={vc['fn']} FP={vc['fp']} TN={vc['tn']} "
            f"Score={challenge_score(vc):.2f}%"
        )

    pooled_rows.sort(key=lambda r: r["record"])
    args.out_csv.parent.mkdir(parents=True, exist_ok=True)
    with open(args.out_csv, "w", newline="") as f:
        writer = csv.DictWriter(
            f,
            fieldnames=["record", "type", "label", "verdict", "reason", "evidence_ch", "evidence_hr", "compute_us"],
        )
        writer.writeheader()
        writer.writerows(pooled_rows)

    summary = score_rows(pooled_rows)
    print("\n=== Pooled Held-Out 5-Fold CV Results (750 records) ===")
    print(f"{'Type':<6s} {'TP':>5s} {'FN':>5s} {'FP':>5s} {'TN':>5s} {'Score':>9s}")
    print("-" * 42)
    for t in ALARM_ORDER + ["ALL"]:
        if t == "ALL":
            print("-" * 42)
        c = summary[t]
        print(f"{t:<6s} {c['tp']:5d} {c['fn']:5d} {c['fp']:5d} {c['tn']:5d} {challenge_score(c):8.2f}%")

    fns = [r for r in pooled_rows if r["label"] == "1" and r["verdict"] == "SUSPECT"]
    print(f"\nMissed true alarms (FN = {len(fns)}):")
    for r in fns:
        print(
            f"  {r['record']} ({r['type']}): reason={r['reason']}, "
            f"evidence_ch={r['evidence_ch']}, evidence_hr={r['evidence_hr']}"
        )


if __name__ == "__main__":
    main()
