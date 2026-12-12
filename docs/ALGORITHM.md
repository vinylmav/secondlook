# SecondLook — Verifier Algorithm (`docs/ALGORITHM.md`)

> Portable C99 implementation lives exclusively in `core/`. Zero heap allocation (`malloc`/`free` absent from verdict objects), zero I/O, bounded loops, caller-provided scratch (`SL_SCRATCH_BYTES = 96 KiB`).

---

## 1. Windowing & Safety Contract

- **Sampling rate:** `SL_FS = 250` Hz.
- **Input window:** `SL_WIN_SAMPLES = 4000` samples (**16 s** ending at alarm onset `[alarm_sample - 4000, alarm_sample)`). Never reads data after alarm onset even on retrospective (`...l`) records.
- **Evaluation sub-window:** `SL_EVAL_SAMPLES = 2500` samples (the **last 10 s** ending at onset). The preceding 6 s warm up IIR filters, beat-detection thresholds, and baseline pulse amplitude.
- **Fail-loud initialization:** `sl_verify()` zeroes `*out` and initializes `verdict = SL_CONFIRMED`, `reason = SL_R_BAD_ARGS`, `evidence_ch = -1` before checking arguments so any invalid input or insufficient scratch returns `SL_CONFIRMED`.
- **NaN handling:** `sl_impute_nan()` builds a per-sample `nan_mask` before filtering, clamping leading/trailing NaNs and linearly interpolating interior gaps so `NaN` never enters an IIR filter. Beats within `±12` samples (`±48 ms`) of a NaN sample are rejected.

---

## 2. Signal Processing Pipeline (`core/`)

### 2.1 IIR Filters (`core/filt.c`)
- **ECG 5–15 Hz bandpass:** Cascade of 2nd-order Butterworth HPF (`fc = 5 Hz`) and 2nd-order Butterworth LPF (`fc = 15 Hz`) at `fs = 250 Hz` in Direct Form II Transposed (`double` accumulators), initialized at DC steady state with 64-sample C1-continuous odd reflection warmup.
- **Pulse 15 Hz low-pass:** 2nd-order Butterworth LPF (`fc = 15 Hz`, `fs = 250 Hz`), DC steady-state initialized.

### 2.2 ECG QRS Detector (`core/qrs.c`)
1. 5–15 Hz bandpass (`sl_ecg_bandpass_5_15`).
2. 5-point derivative `(-x[n-2] - 2x[n-1] + 2x[n+1] + x[n+2]) / 8` (zeroed across NaN transitions), squared, and smoothed with a `38`-sample (`152 ms`) moving-window mean (`MWI`).
3. Adaptive Pan-Tompkins `SPKI` / `NPKI` thresholding (`THRESH1 = NPKI + 0.25*(SPKI - NPKI)`), initialized robustly from the 3rd-highest of four 0.5 s blocks in the first 2 s to resist startup spikes.
4. `200 ms` (`50`-sample) refractory period, T-wave discrimination in `200..360 ms` (`< 0.45 * last_mwi_pk` or `< 0.50 * last_qrs_amp`), and search-back at `0.5 * THRESH1` when RR exceeds `1.66 * rr_avg` (minimum `360 ms` from prior beat).

### 2.3 Pulsatile Beat Detector (`core/pulse.c`, PPG & ABP)
1. 15 Hz low-pass (`sl_pulse_lowpass_15`).
2. Slope-Sum Function (`SSF`) over `32` samples (`128 ms`): `SSF[n] = sum_{k=n-31..n} max(0, lp[k] - lp[k-1])`.
3. Adaptive `SPKI` / `NPKI` threshold with `300 ms` (`75`-sample) refractory period and `1.66 * rr_avg` search-back.
4. Pulse amplitude (`peak - foot`) measured from diastolic trough before `SSF` peak to systolic maximum after `SSF` peak.

### 2.4 Signal Quality Index (`core/sqi.c`)
Computed per channel in `[0.0, 1.0]` over the last 10 s:
- `SL_CH_OTHER` (e.g. `RESP`) → `0.0`.
- Penalizes missing (`NaN`) fraction (`0.0` if `> 35%`), continuous flat segments (`>= 1.0 s` identical samples → `0.05`), low peak-to-peak 2.5 s bins (`< 0.04 mV` ECG, `< 0.025 NU` PPG, `< 5.0 mmHg` ABP), saturation/clipping, out-of-range values, `< 3` beats in the last 10 s, implausible RRs outside `[25, 220]` bpm, RR irregularity (`MAD/median` and `CV = std/mean`), beat-amplitude spikes/oscillations, and unexpected long pauses (`> 2.4 s` with high RR CV or `> 3.2 s`).
- For **ABP**, requires median pulse pressure `>= p->abp_min_pp_mmhg` (`10.0 mmHg`) and physiological mean pressure `[15, 260]` mmHg.
- For **PPG**, requires median pulse amplitude `>= 0.03 NU`.

---

## 3. Verification Rules & Frozen Parameters (`core/rules.c`, `core/sl_params.h`)

Only channels with `kind` in `{ECG, PPG, ABP}` and `sqi >= p->sqi_good` are **good**. If no channel is good → `SL_CONFIRMED` (`SL_R_NO_EVIDENCE`).

| Alarm | Code | `SL_SUSPECT` Condition (evaluated over last 10 s) | Otherwise |
|---|---|---|---|
| Asystole | `SL_ASY` | A good channel has `>= 3` beats with every gap `< asy_max_gap_s` | `CONFIRMED` |
| Bradycardia | `SL_EBR` | A good channel has minimum 5-beat HR `>= ebr_ok` and max gap `< 3.0 s` | `CONFIRMED` |
| Tachycardia | `SL_ETC` | `>= 1` good channel AND **all** good channels have max 17-beat HR `<= etc_ok` (if `< 17` beats in 16 s, max 5-beat HR `<= etc_ok`) | `CONFIRMED` |
| Ventricular Tachycardia | `SL_VTA` | **All** ECG channels have `sqi < sqi_good` AND a good pulsatile (`PPG`/`ABP`) channel has regular beats (`rr_cv < vta_max_cv`, max gap `< 2.0 s`, mean HR in `(30, vta_max_hr)`) | `CONFIRMED` |
| Ventricular Fib/Flutter | `SL_VFB` | A good pulsatile (`PPG`/`ABP`) channel has sustained pulses (`>= 3` eval beats, max gap `< 2.0 s`) with no beat amplitude `< (1 - vfb_max_drop) * baseline_amp` | `CONFIRMED` |

### Frozen Parameters (`core/sl_params.h`)

Chosen as the 5-fold stratified CV consensus across the 4-fold training selections (`seed = 2015`):

| Parameter | Frozen Value | Meaning |
|---|---|---|
| `sqi_good` | `0.90f` | Minimum channel SQI to trust as independent evidence |
| `ebr_ok` | `50.0f` bpm | Minimum 5-beat HR to refute bradycardia |
| `etc_ok` | `105.0f` bpm | Maximum 17-beat HR across all good channels to refute tachycardia |
| `asy_max_gap_s` | `3.0f` s | Maximum allowed beat gap to refute asystole |
| `vta_max_hr` | `100.0f` bpm | Maximum regular pulse HR to refute VT when ECG SQI is low |
| `vta_max_cv` | `0.20f` | Maximum RR coefficient of variation for regular pulse in VTA |
| `vfb_max_drop` | `0.50f` | Maximum allowed fractional pulse amplitude drop in VFB |
| `abp_min_pp_mmhg` | `10.0f` mmHg | Minimum median ABP pulse pressure for valid ABP |

---

## 4. Reason Codes (`sl_reason_t`)

| Code | Name | Meaning / Human-Readable Summary |
|---|---|---|
| `1` | `SL_R_NO_EVIDENCE` | `No independent signal good enough - alarm confirmed` |
| `2` | `SL_R_ASY_BEATS` | `Second ECG lead / Pulse waveform shows steady beats at <HR>/min` |
| `3` | `SL_R_EBR_RATE` | `Second ECG lead / Pulse waveform shows steady beats at <HR>/min` |
| `4` | `SL_R_ETC_RATE` | `Second ECG lead / Pulse waveform shows steady beats at <HR>/min` |
| `5` | `SL_R_VTA_PULSE` | `Pulse waveform regular at <HR>/min with poor ECG lead` |
| `6` | `SL_R_VFB_PULSE` | `Pulse waveform sustained at <HR>/min` |
| `7` | `SL_R_CONFIRMED_EVENT` | `Independent channels agree - alarm confirmed` |
| `8` | `SL_R_BAD_ARGS` | `Fail-loud fallback - alarm confirmed` |
| `9` | `SL_R_VERIFIER_DOWN` | `Verifier unavailable - sounding full alarm` (annunciator) |
| `10` | `SL_R_NO_VERDICT_IN_TIME` | `Hold deadline expired - sounding full alarm` (annunciator) |
| `11` | `SL_R_MAX_QUIET_REACHED` | `30 s quiet cap reached - escalating to full alarm` (annunciator) |
