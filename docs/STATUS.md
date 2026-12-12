# SecondLook — Phase Status Log

> Gate checklist and verification evidence log. One entry appended per phase gate.

## 2026-12-11 03:03 EST — Phase P1 (Data pipeline)

### Gate Checklist
- [x] `tools/pyproject.toml` configured with `uv` (`numpy`, `scipy`, `wfdb`, `scikit-learn`, `matplotlib`).
- [x] `tools/fetch_data.sh` idempotently fetches all 750 PhysioNet/CinC Challenge 2015 training records into `data/raw/` and verifies `SHA256SUMS`.
- [x] All 750 `.slr` files written to `data/slr/`; `convert.py --check` matches `ALARMS` 1:1.
- [x] Exact PhysioNet citation and `--check` per-type table recorded in `docs/DATA.md` (and citation in `README.md`).

### Evidence
Command:
```sh
./tools/fetch_data.sh
uv run --directory tools python convert.py
uv run --directory tools python convert.py --check
```
Output excerpt:
```text
[fetch_data] Done. 750 records verified in /Users/maverick/ssa/secondlook/data/raw.
[convert] Wrote 750 .slr files to /Users/maverick/ssa/secondlook/data/slr (missing/NaN samples=3310217, clamped valid samples=0).
Verified 750 .slr files (total INT16_MIN missing samples = 3310217):

Alarm Type                | Code |  True | False | Total |  ...s |  ...l
--------------------------------------------------------------------------
Asystole                  | ASY  |    22 |   100 |   122 |    59 |    63
Bradycardia               | EBR  |    46 |    43 |    89 |    45 |    44
Tachycardia               | ETC  |   131 |     9 |   140 |    72 |    68
Ventricular_Tachycardia   | VTA  |    89 |   252 |   341 |   169 |   172
Ventricular_Flutter_Fib   | VFB  |     6 |    52 |    58 |    30 |    28
--------------------------------------------------------------------------
Total                     | ALL  |   294 |   456 |   750 |   375 |   375
```

### What Is Next
- **P0 (in parallel):** Complete Option A (`lima` + `qemu` + QNX SDP 8.0) and verify `qnx/hello` on the QNX 8.0 target, create public GitHub repo `secondlook`, and merge `p1-data`.
- **P2 (host-only):** Implement portable C99 verifier core (`core/`), synthetic unit tests, `host/sleval_host.c`, and 5-fold CV tuning (`tools/cv_eval.py`).

## 2026-12-11 23:42 EST — Phase P2 (Portable C verifier core + host evaluation)

### Gate Checklist
- [x] `core/tests/run_tests.sh` passes (`test_filters`, `test_synthetic`, and `nm -u` zero-malloc check).
- [x] `tools/cv_eval.py` (5-fold stratified CV, `seed=2015`, 60 combos) produces the pooled held-out table in `docs/RESULTS.md`.
- [x] Missed true alarms (`FN = 9` pooled held-out; `FN = 6` frozen parameters) recorded honestly with per-record root causes in `docs/RESULTS.md`.
- [x] Final frozen parameters (`sqi_good=0.90f`, `ebr_ok=50.0f`, `etc_ok=105.0f`) committed in `core/sl_params.h`, and algorithm documented in `docs/ALGORITHM.md`.

### Evidence
Commands:
```sh
./core/tests/run_tests.sh
cc -std=c99 -O2 -Wall -Wextra -Werror host/sleval_host.c core/slr.c core/filt.c core/qrs.c core/pulse.c core/sqi.c core/rules.c -lm -o build/sleval_host
./build/sleval_host data/slr/*.slr > build/host_frozen.csv
uv run --directory tools python cv_eval.py
```
Output excerpt:
```text
PASS zero-malloc check (nm -u)
PASS test_bandpass_response (r10=0.629, r05=0.0072, r60=0.0292)
PASS test_lowpass_response (r2=14.024, r60=0.0292)
PASS test_nan_imputation
PASS test_qrs_and_pulse_accuracy
PASS test_rules_and_fail_loud
[core/tests] All unit tests passed.

=== Pooled Held-Out 5-Fold CV Results (750 records) ===
Type      TP    FN    FP    TN     Score
------------------------------------------
ASY       21     1    11    89    87.30%
EBR       41     5     6    37    71.56%
ETC      129     2     2     7    91.89%
VTA       88     1   225    27    33.33%
VFB        6     0    31    21    46.55%
------------------------------------------
ALL      285     9   275   181    59.29%
```

### What Is Next
- **P0 (Gate P0):** Finish installing `lima` + `qemu`, install QNX SDP 8.0 from `~/Downloads/qnx-setup-2.0.4-202501021438-linux.run`, boot QEMU `x86_64` QNX 8.0 target, and prove `qnx/hello` runs on target.
- **P3 (`p3-runtime`):** Do not start P3 until Gate P0 (`qcc` + target verified) passes!


