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

## 2026-12-14 23:21 EST — Phase P0 (Setup)

### Gate Checklist
- [x] Public GitHub repo `https://github.com/vinylmav/secondlook` created with Apache-2.0 `LICENSE` visible in About.
- [x] `qnx/hello` built by `qnx/Makefile` (`qcc -Vgcc_ntox86_64`) runs on the QNX 8.0 QEMU `x86_64` target.
- [x] Target toolchain and binary availability (`slm`, `secpolpush`, `secpolgenerate`, `/proc/boot`) recorded below.

### Evidence
Commands:
```sh
qcc -V
make -C qnx clean all
scp -P 2222 qnx/hello root@127.0.0.1:/tmp/hello
ssh -p 2222 root@127.0.0.1 'uname -a && /tmp/hello && which slm secpolpush secpolgenerate; ls /proc/boot'
```
Output excerpt:
```text
cc: targets available in /home/maverick.guest/qnx800/host/linux/x86_64/etc/qcc:
	12.2.0,gcc_ntox86_64_gpp
	12.2.0,gcc_ntox86_64_cxx
	12.2.0,gcc_ntoaarch64le_cxx
	12.2.0,gcc_ntoaarch64le
	12.2.0,gcc_ntox86_64	(default)
	12.2.0,gcc_ntoaarch64le_gpp

QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
SecondLook QNX hello world (pid=675861)
```
Target tool availability (stock `mkqnximage --type=qemu --arch=x86_64` default image):
- `/system/bin/secpol` and `/system/bin/secpolmonitor` present; `slm`, `secpolpush`, `secpolgenerate` are not in default `/system/bin` (present in SDP `$QNX_TARGET/x86_64/usr/sbin/slm` and `$QNX_TARGET/x86_64/bin/secpol*` — will enable/include via `mkqnximage` snippets/options in P4).
- `/proc/boot` includes `procnto-smp-instr`, `ksh`, `on`, `waitfor`, `ability`, `pidin`, `slogger2`, `slog2info`, `libsecpol.so.1`, `libslog2.so.1`, `libsocket.so.4`.

### What Is Next
- **P3 (`p3-runtime`):** Implement `qnx/include/sl_proto.h`, `qnx/include/sl_ring.h`, `bedsim`, `verifier`, `annunciator`, and `slinject`, then verify end-to-end on the QNX 8.0 target.

## 2026-12-15 00:19 EST — Phase P3 (QNX runtime)

### Gate Checklist
- [x] `qnx/Makefile` compiles `annunciator`, `bedsim`, `verifier`, and `slinject` cleanly with `qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror`.
- [x] End-to-end on QNX 8.0 target: false asystole (`a109l`) -> `QUIET` (`ASY_BEATS`, `hr=59.6`), true asystole (`a161l`) -> `LOUD` (`NO_EVIDENCE`), with our verifier compute latency printed (`14501us`, `7903us`).
- [x] `slay -f verifier` during run -> active slot forced `LOUD` (`VERIFIER_DOWN`) and next alarm (`a109l`) immediately `LOUD` with reason `VERIFIER_DOWN`.

### Evidence
```text
[ann] ready on secondlook_ann (bedsim_uid=1001 verifier_uid=1002)
[ann] VERIFIER UP pid=1736728 chid=1 scoid=65538
[ann] QUIET id=1 ASYSTOLE                 reason=ASY_BEATS ev_ch=2 hr=59.6 compute=14501us
[ann] LOUD  id=2 ASYSTOLE                 reason=NO_EVIDENCE ev_ch=-1 hr=0.0 compute=7903us
[ann] VERIFIER DOWN — forcing active slots LOUD
[ann] LOUD  id=1 ASYSTOLE                 reason=VERIFIER_DOWN ev_ch=-1 hr=0.0 compute=0us
[ann] LOUD  id=3 ASYSTOLE                 reason=VERIFIER_DOWN ev_ch=-1 hr=0.0 compute=0us
```

### What Is Next
- **P4 (`p4-safety`):** Implement `slforge`, `target/faults.sh` (F1–F8 × 10 runs), `target/slm-secondlook.xml` (or `mkqnximage` snippets + SLM), and `target/secondlook.policy` (or UID fallback within 3 h box), plus `docs/SAFETY.md`.

## 2026-12-15 03:07 EST — Phase P4 (Safety: fault tests, SLM, security policy)

### Gate Checklist
- [x] `target/faults.sh --iters 10` passes **10/10 on all 8 tests** (`OVERALL: 80 of 80 passed`) on QNX 8.0 QEMU `x86_64`; documented in `docs/SAFETY.md`.
- [x] System cold-boots straight into SecondLook via SLM (`/dev/slm_secondlook` started by `target/snippets/post_start.custom`) with all 6 components `ACTIVE INITIALIZED`.
- [x] Immutable QNX security policy (`mkqnximage --secpol=secure`, `target/secondlook.policy`) active; F5 `on -T wardview_t /data/secondlook/bin/slforge` refused at kernel level (`errno=1: Operation not permitted`).

### Evidence
```text
SUMMARY F1: 10 of 10 passed
SUMMARY F2: 10 of 10 passed
SUMMARY F3: 10 of 10 passed
SUMMARY F4: 10 of 10 passed
SUMMARY F5: 10 of 10 passed
SUMMARY F6: 10 of 10 passed
SUMMARY F7: 10 of 10 passed
SUMMARY F8: 10 of 10 passed
OVERALL: 80 of 80 passed

# After QEMU cold reboot:
annunciator  /data/secondlook/bin/annunciator  ACTIVE    INITIALIZED  225303
bedsim-ecg   /data/secondlook/bin/bedsim       ACTIVE    INITIALIZED  245780
bedsim-ppg   /data/secondlook/bin/bedsim       ACTIVE    INITIALIZED  245781
bedsim-abp   /data/secondlook/bin/bedsim       ACTIVE    INITIALIZED  245782
verifier     /data/secondlook/bin/verifier     ACTIVE    INITIALIZED  245785
wardview     /data/secondlook/bin/wardview     ACTIVE    INITIALIZED  245784
REFUSED at name_open (uid=1003 errno=1: Operation not permitted)
```

### What Is Next
- **P5 (`p5-wardview`):** Implement full `qnx/wardview/wardview.c` (HTTP+SSE), offline `web/index.html`, QNX `qnx/sleval/sleval.c` (750-record diff against `build/host_frozen.csv`), and 6-record demo playlist in `docs/DEMO.md`.

## 2026-12-15 08:30 EST — Phase P5 (Ward dashboard + on-target 750-record evaluation)

### Gate Checklist
- [x] `qnx/wardview/wardview.c` (`port 8080`, `GET /`, `GET /api/state`, `GET /api/stream` 10 Hz SSE -> 50 Hz decimated channels, `O_RDONLY`/`PROT_READ` shm, `wardview_t` UID `1003` prio `10`) and single-file offline `web/index.html` run live from the QNX target at `http://127.0.0.1:8080`.
- [x] Live dashboard screenshots captured in `docs/wardview-quiet.png` (`a163l` false ASY -> `QUIET`) and `docs/wardview-loud.png` (`a167l` true ASY -> `LOUD`).
- [x] `qnx/sleval/sleval.c` compiled with `qcc` and executed on QNX across all 750 `.slr` files (`build/qnx_frozen.csv`): `diff -u` on columns 1–7 against `build/host_frozen.csv` returns **0 differences across 750 records**.
- [x] 6-record retrospective (`...l`) demo playlist (`a163l`, `a109l`, `a167l`, `t383l`, `v221l`, `b331l`) verified live on QNX and documented in `docs/DEMO.md`.

### Evidence
```text
diff -u <(cut -d, -f1-7 build/host_frozen.csv) <(cut -d, -f1-7 build/qnx_frozen.csv)
# -> Wrote build/qnx_frozen.csv rows: 750
# -> PARITY DIFF: IDENTICAL (0 differences across 750 records)

a109l,ASY,0,SUSPECT,ASY_BEATS,2,59.6,2120
a163l,ASY,0,SUSPECT,ASY_BEATS,2,76.9,1912
a167l,ASY,1,CONFIRMED,NO_EVIDENCE,-1,0.0,2398
b331l,EBR,0,SUSPECT,EBR_RATE,2,79.6,2291
t383l,ETC,0,SUSPECT,ETC_RATE,2,95.4,2024
v221l,VTA,1,CONFIRMED,CONFIRMED_EVENT,-1,0.0,2511
```

### What Is Next
- **P7 (`p7-packaging`):** Populate `README.md` (§7.1 all 8 sections), create `docs/QNX-EVIDENCE.md` (§7.2 API map + timestamps), verify clean-clone build reproducibility, commit & open PR, and guide Maverick through PR merges + `< 3:00` YouTube recording + Devpost submission.

## 2026-12-15 08:35 EST — Phase P7 (Packaging & reproducible clean-clone build)

### Gate Checklist
- [x] `README.md` populated with all 8 §7.1 sections (Drew et al. 2014 problem, safety invariant, §3.1 topology, RTOS design reasoning without cross-OS benchmarks, CV + 80/80 + QNX parity results, build & run instructions with `qcc -Vgcc_ntox86_64`, `docs/QNX-EVIDENCE.md` link, PhysioNet ODC-By 1.0 citation, Apache-2.0, disclaimer).
- [x] `docs/QNX-EVIDENCE.md` created with complete file-to-API map and `docs/DEMO.md` video timestamps.
- [x] Reproducible clean-clone verification executed from fresh worktree (`git archive` -> temp clean dir -> `./core/tests/run_tests.sh` + `make -C qnx clean all`).

### What Is Next
- Merge open PRs `#3 -> #4 -> #5 -> #6` into `main` on GitHub (`https://github.com/vinylmav/secondlook/pulls`).
- Record `< 3:00` YouTube demo following `docs/DEMO.md` (with only SecondLook WebAudio tones) and submit Devpost (Robotics & Medical) before **12:00 pm ET**.







