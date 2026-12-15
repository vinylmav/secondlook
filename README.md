# SecondLook

Fail-loud bedside arrhythmia alarm cross-verification on **QNX Neutrino 8.0** (QNX Global Hackathon — Robotics & Medical).

---

## 1. The 30-Second Problem

ICU bedside monitors drown clinicians in false alerts. In the 31-day UCSF Medical Center study by **Drew et al. (2014, *PLOS ONE*)**, 461 ICU patients triggered **2,558,760 unique alarms** (**187 audible alarms per bed per day**), and **88.8% of annotated arrhythmia alarms were false positives**. Yet in **91% of false asystole alarms**, valid cardiac beats were simultaneously visible on an unobstructed secondary ECG lead or arterial pulse waveform (PLETH / ABP).

---

## 2. What SecondLook Does & Safety Invariant

**Safety Invariant:** *An alarm only gets quieter if a healthy verifier delivers a `SUSPECT` verdict before the 250 ms hold deadline. Every failure makes it louder.*

Every monitor alarm passes through three supervised states managed by the safety-critical `annunciator`:
- **`HOLDING` (max 250 ms):** Alarm is briefly held while non-blocking pulse verification runs; if no `SUSPECT` verdict returns before 250 ms (`NO_VERDICT_IN_TIME`), it sounds **`LOUD`**.
- **`QUIET` (max 30 s, rechecked every 10 s):** Independent good-quality lead/pulse confirms regular cardiac activity (e.g. `ASY_BEATS` at `76.9/min`). Logged quietly to clinical staff and re-verified on live post-alarm data every 10 s; escalates to **`LOUD`** unconditionally at 30 s (`MAX_QUIET_REACHED`) or if corroborating signal degrades.
- **`LOUD`:** Immediate audible horn + assertive banner whenever true arrhythmia is unrefuted, signal quality drops, verifier hangs (`NO_VERDICT_IN_TIME`), or verifier disconnects (`VERIFIER_DOWN`).

---

## 3. System Architecture (Non-Blocking QNX Topology)

```text
bedsim (ecg, uid 1001, prio 50) ──MsgSend ALARM──────────────────────▶ annunciator (uid 0, prio 60)
verifier (uid 1002, prio 40)   ──MsgSend HELLO{pid,chid} / VERDICT───▶ annunciator (replies immediately)
annunciator                    ──ConnectAttach + MsgSendPulse────────▶ verifier    (non-blocking pulses)
annunciator                    ──writes──────────────────────────────▶ /sl_events  (O_RDONLY elsewhere)
bedsim (ecg, ppg, abp)         ──writes──────────────────────────────▶ /sl_bed4_*  (O_RDONLY elsewhere)
slinject (inject_t)            ──devctl──────────────────────────────▶ /dev/sl/bed4/<dev>
wardview (uid 1003, prio 10)   ──HTTP/1.1 + 10 Hz SSE (:8080)────────▶ Web Browser (web/index.html)
```

---

## 4. Why a Real-Time OS (QNX Neutrino 8.0)

*Design reasoning (no cross-OS benchmark comparisons):*
1. **Bounded hold deadline without blocking:** `name_attach()` clients cannot safely wait on synchronous `MsgSend()` replies from untrusted workers. Instead, `verifier` connects once (`HELLO{pid, chid}`), and `annunciator` uses kernel `ConnectAttach()` + non-blocking `MsgSendPulse()` while a priority-60 `timer_create(CLOCK_MONOTONIC)` guarantees the 250 ms `HOLDING` deadline.
2. **Strict priority ordering:** `SCHED_FIFO` priorities **60** (`annunciator`) > **50** (`bedsim`) > **40** (`verifier`) > **30** (test CPU hog) > **10** (`wardview`) ensure competing dashboard or background work never starves alarm gating or signal ingestion.
3. **Crash & hang isolation:** If `verifier` terminates, the kernel delivers `_PULSE_CODE_DISCONNECT` to `annunciator`, forcing active slots **`LOUD`** immediately (`VERIFIER_DOWN`) while `slm` restarts `verifier`.
4. **Restartable drivers:** `bedsim` runs three isolated resource-manager instances (`ecg`, `ppg`, `abp`); stopping `bedsim-ppg` expires its shared-memory `heartbeat_ns` (`> 400 ms`) so `verifier` refuses stale pulse evidence (`NO_EVIDENCE` -> `LOUD`).
5. **Kernel-enforced privilege separation:** Compiled with `mkqnximage --secpol=secure`, `wardview_t` (UID `1003`) has zero `channel_connect` capability to `annunciator_t`, `verifier_t`, or `bedsim_t` — forgery attempts (`slforge`) are refused in kernel (`errno=1`).

---

## 5. Results (Our Software Only)

- **Algorithmic evaluation (750 PhysioNet/CinC Challenge 2015 records):**
  - 5-fold stratified CV (`seed=2015`): `TP=285`, `FN=9`, `FP=275`, `TN=181`, Challenge Score **`59.29%`** ([docs/RESULTS.md](docs/RESULTS.md)).
  - Frozen consensus thresholds (`core/sl_params.h`, `sqi_good=0.90`, `ebr_ok=50.0`, `etc_ok=105.0`): `TP=288`, `FN=6`, `FP=276`, `TN=180`, Score **`60.47%`** — catching **88/100 false asystoles**, **35/43 false bradycardias**, and **6/9 false tachycardias**.
  - **QNX 8.0 target parity (`qnx/sleval/sleval.c`):** Running natively on QNX 8.0 across all 750 `.slr` files matches the host CSV across all 7 decision columns with **`0` differences**.
- **Fault-injection suite (`target/faults.sh --iters 10`):** **`80 of 80 passed`** (`10/10` across all 8 faults F1–F8), plus cold-reboot SLM auto-start and kernel `slforge` refusal ([docs/SAFETY.md](docs/SAFETY.md)).

![WardView Quiet Telemetry](docs/wardview-quiet.png)

---

## 6. Build & Run (Clean Clone)

- **Target OS:** QNX SDP 8.0 (`QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`), QEMU `x86_64` (`-smp 2`)
- **Compiler (`qcc -V`):**
  ```text
  12.2.0,gcc_ntox86_64 (default)
  ```

```sh
# 1. Fetch & convert the 750 PhysioNet/CinC 2015 records on host
./tools/fetch_data.sh
uv run --directory tools python convert.py
uv run --directory tools python convert.py --check

# 2. Run C99 unit tests & host evaluation
./core/tests/run_tests.sh
mkdir -p build
cc -std=c99 -O2 -Wall -Wextra -Werror host/sleval_host.c \
  core/slr.c core/filt.c core/qrs.c core/pulse.c core/sqi.c core/rules.c \
  -lm -o build/sleval_host
./build/sleval_host data/slr/*.slr > build/host_frozen.csv

# 3. Cross-compile for QNX 8.0 x86_64 (with qnxsdp-env.sh sourced)
make -C qnx clean all

# 4. Deploy to QNX QEMU target (SSH :2222, HTTP :8080) & run 80-iteration fault suite
./target/install.sh 127.0.0.1 data/slr/a163l.slr data/slr/a109l.slr data/slr/a167l.slr data/slr/a439l.slr data/slr/t383l.slr data/slr/v221l.slr data/slr/b331l.slr
ssh -p 2222 -i ~/qnx-target/qnx_id_ed25519 root@127.0.0.1 '/data/secondlook/faults.sh --iters 10'

# 5. Open live ward dashboard in host browser
open http://127.0.0.1:8080/
```

---

## 7. QNX Evidence & Docs

- [docs/QNX-EVIDENCE.md](docs/QNX-EVIDENCE.md) — API-to-file map (`name_attach`, `MsgSendPulse`, `_PULSE_CODE_DISCONNECT`, `resmgr`, `slm`, `secpol=secure`)
- [docs/ALGORITHM.md](docs/ALGORITHM.md) — Portable C99 DSP pipeline & alarm rules
- [docs/RESULTS.md](docs/RESULTS.md) — 5-fold CV table & honest missed-alarm breakdown
- [docs/SAFETY.md](docs/SAFETY.md) — Priority architecture, 80/80 fault suite, SLM, and security policy
- [docs/DEMO.md](docs/DEMO.md) — 6-record retrospective demo playlist & `< 3:00` video script
- [docs/STATUS.md](docs/STATUS.md) — Phase-by-phase gate checklist & logs

---

## 8. Data Credit, License & Disclaimer

Demo recordings are from the **PhysioNet/Computing in Cardiology Challenge 2015** training dataset (750 ICU arrhythmia recordings, **Open Data Commons Attribution License v1.0**):

> Clifford GD, Silva I, Moody B, Li Q, Kella D, Shahin A, Kooistra T, Perry D, Mark RG. *The PhysioNet/Computing in Cardiology Challenge 2015: Reducing False Arrhythmia Alarms in the ICU.* 2015 Computing in Cardiology Conference (CinC), pp. 273–276, IEEE. https://www.cinc.org/archives/2015/pdf/0273.pdf

- **License:** Apache-2.0 — see [LICENSE](LICENSE).
- **Disclaimer:** **Research demo, not a medical device.** SecondLook is an academic/hackathon real-time systems prototype evaluated solely on retrospective public recordings and is not cleared for clinical diagnosis or patient monitoring.
