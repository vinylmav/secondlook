# SecondLook — Host Evaluation Results (`docs/RESULTS.md`)

> **Honest caveat:** 750 public records, 5-fold CV, no hidden test set; not clinical validation.
> All compute timings reported below measure **our own software** (`sl_verify`), never QNX OS performance.

---

## 1. Cross-Validation Protocol (`tools/cv_eval.py`)

- **Dataset:** All 750 PhysioNet/CinC Challenge 2015 training records (`data/slr/*.slr`), using only the 16 s window ending at `alarm_sample = 75000` (`[71000, 75000)`).
- **Splitting:** 5-fold cross-validation stratified by `(alarm_type, label)` with fixed random seed `2015`.
- **Grid (60 combinations):**
  - `sqi_good` ∈ `{0.65, 0.72, 0.78, 0.85, 0.90}`
  - `ebr_ok` ∈ `{45.0, 50.0, 55.0, 60.0}`
  - `etc_ok` ∈ `{105.0, 115.0, 130.0}`
- **Selection objective (on 4 training folds only):** Minimize missed true alarms (`FN`) first, then maximize false alarms caught (`TN`), then maximize challenge score `(TP + TN) / (TP + TN + FP + 5·FN)`, where positive = alarm sounded (`CONFIRMED`).

### Per-Fold Held-Out Results

| Fold | `n` | Selected `(sqi_good, ebr_ok, etc_ok)` | TP | FN | FP | TN | Challenge Score |
|---|---:|---|---:|---:|---:|---:|---:|
| Fold 0 | 150 | `(0.90, 50.0, 105.0)` | 59 | 1 | 49 | 41 | 64.94% |
| Fold 1 | 150 | `(0.90, 50.0, 105.0)` | 58 | 1 | 50 | 41 | 64.29% |
| Fold 2 | 150 | `(0.78, 45.0, 130.0)` | 55 | 3 | 53 | 39 | 58.02% |
| Fold 3 | 150 | `(0.85, 50.0, 115.0)` | 58 | 1 | 62 | 29 | 56.49% |
| Fold 4 | 150 | `(0.90, 50.0, 105.0)` | 55 | 3 | 61 | 31 | 53.09% |

---

## 2. Pooled Held-Out 5-Fold CV Table (750 Records)

| Type | True Alarms Confirmed (TP) | True Alarms Missed (FN) | False Alarms Sounded (FP) | False Alarms Caught (TN) | Challenge Score |
|---|---:|---:|---:|---:|---:|
| `ASY` (Asystole) | 21 | 1 | 11 | 89 | 87.30% |
| `EBR` (Bradycardia) | 41 | 5 | 6 | 37 | 71.56% |
| `ETC` (Tachycardia) | 129 | 2 | 2 | 7 | 91.89% |
| `VTA` (Ventricular Tachycardia) | 88 | 1 | 225 | 27 | 33.33% |
| `VFB` (Ventricular Fib/Flutter) | 6 | 0 | 31 | 21 | 46.55% |
| **ALL** | **285** | **9** | **275** | **181** | **59.29%** |

- False alarms caught silently (`TN`): **181 / 456 (39.7%)** (including **89.0%** of false asystoles and **86.0%** of false bradycardias).
- True alarm sensitivity: **285 / 294 (96.9%)**.

### Evaluation With Frozen Consensus Parameters (`core/sl_params.h`: `0.90, 50.0, 105.0`)

| Type | TP | FN | FP | TN | Challenge Score |
|---|---:|---:|---:|---:|---:|
| `ASY` | 21 | 1 | 12 | 88 | 86.51% |
| `EBR` | 44 | 2 | 8 | 35 | 81.44% |
| `ETC` | 129 | 2 | 3 | 6 | 91.22% |
| `VTA` | 88 | 1 | 222 | 30 | 34.20% |
| `VFB` | 6 | 0 | 31 | 21 | 46.55% |
| **ALL** | **288** | **6** | **276** | **180** | **60.47%** |

- `sl_verify` compute time on host across 750 records (`build/sleval_host`): `min = 49 µs`, `median = 132 µs`, `p95 = 297 µs`, `max = 675 µs` (all well under the 250 ms hold deadline).

---

## 3. Missed True Alarms (Pooled Held-Out FN = 9)

Every missed true alarm from the pooled held-out CV run is listed honestly below without post-hoc held-out tuning:

| Record | Type | Reason | Evidence Channel & HR | Observed Root Cause |
|---|---|---|---|---|
| `a670s` | `ASY` | `ASY_BEATS` | `ch0 (II)`, `70.4 bpm` | `II` & `V` show regular `70 bpm` complexes (paced/clipped at `1.5 mV`), while `ch2 (ABP)` dropped flat in the final `4.08 s` (`SQI=0.42`); ASY rule trusts any single good channel with `< 3 s` gaps. |
| `b187l` | `EBR` | `EBR_RATE` | `ch0 (II)`, `112.8 bpm` | In Fold 2 (`sqi_good=0.78`, `ebr_ok=45.0`), `ch0 (II)` (`SQI=0.86`) over-counted high-frequency artifact/T-waves at `112.8 bpm` and `ch2 (PLETH)` was `45.4 bpm` (`>= 45.0`); frozen `ebr_ok=50.0` + `sqi_good=0.90` catches this (`CONFIRMED`). |
| `b379l` | `EBR` | `EBR_RATE` | `ch2 (PLETH)`, `75.7 bpm` | `ch1 (MCL)` showed true bradycardia `min5=39.7 bpm`, while `ch2 (PLETH)` had `75.7 bpm` (`SQI=1.00`, `dom_freq=1.50 Hz`) and triggered `EBR_RATE`. |
| `b734s` | `EBR` | `EBR_RATE` | `ch1 (V)`, `45.4 bpm` | In Fold 2 (`ebr_ok=45.0`), all 3 channels (`II`, `V`, `PLETH`) had `min5 = 45.1..45.4 bpm` right at the `45 bpm` cutoff; frozen `ebr_ok=50.0` confirms it. |
| `b820s` | `EBR` | `EBR_RATE` | `ch1 (V)`, `68.3 bpm` | In Fold 2 (`sqi_good=0.78`), `ch1 (V)` (`SQI=0.82`) double-counted T-waves (`68.3 bpm`) while `ch2 (PLETH)` showed `min5=36.7 bpm`; frozen `sqi_good=0.90` rejects `ch1 (V)` and confirms it. |
| `b832s` | `EBR` | `EBR_RATE` | `ch2 (PLETH)`, `117.0 bpm` | `ch0 (II)` showed regular `min5=39.6 bpm` (`SQI=1.00`), while `ch2 (PLETH)` showed `117.0 bpm` (`SQI=0.99`, `dom_freq=2.10 Hz`); single-good-channel EBR rule trusted `PLETH`. |
| `t418s` | `ETC` | `ETC_RATE` | `ch2 (ABP)`, `93.6 bpm` | In Fold 2 (`etc_ok=130.0`), `II`/`V` had a short `204.8 bpm` burst (`max5=204.8`) whose 17-beat average was `118.1 bpm` (`<= 130.0`), while `ABP` showed `93.6 bpm`. |
| `t762s` | `ETC` | `ETC_RATE` | `ch2 (PLETH)`, `100.3 bpm` | With `sqi_good=0.90`, `II` (`SQI=0.87`, `max17=150.5`) and `V` (`SQI=0.85`, `max17=143.5`) fell just under `0.90`, leaving `PLETH` (`SQI=0.95`, `max17=100.3 <= 105.0`). |
| `v188s` | `VTA` | `VTA_PULSE` | `ch2 (PLETH)`, `63.0 bpm` | With `sqi_good=0.90`, `II` (`SQI=0.72`, `151 bpm`) and `V` (`SQI=0.80`, `153 bpm`) were marked below `0.90`, allowing regular `PLETH` (`63.0 bpm`) to classify as `SUSPECT`. |
