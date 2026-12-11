# SecondLook — Build Plan (QNX Global Hackathon)

> **Agent: read this whole file before doing anything. Re-read §0 and your current phase at the start of every session.**
> This plan is the spec. Do not add features, change architecture, or reorder phases. If something in it is wrong or impossible, stop, write the problem and your proposed change in `docs/DECISIONS.md`, and ask the human before acting.

---

## 0. Ground rules (apply to every phase)

### 0.1 What we are building (one paragraph — never expand it)
SecondLook is a bedside process group on **QNX 8.0** that checks every patient-monitor arrhythmia alarm against the patient's *other* signals (second ECG lead, pulse-oximeter waveform, arterial blood-pressure waveform) before it sounds. Each alarm gets one of three outcomes within a **250 ms hold deadline**:
- **CONFIRMED** → full alarm immediately.
- **SUSPECT** (an independent good-quality channel shows a normal heartbeat) → a quiet "Bed 4: check ECG leads" notice instead of the siren; rechecked every 10 s; **full alarm after at most 30 s** regardless.
- **No verdict in time / checker crashed / checker hung / data missing** → full alarm.

**Safety invariant (the whole project exists to prove this):** *An alarm only gets quieter if a healthy verifier delivers a SUSPECT verdict before the deadline. Every failure makes it louder.*

Demo data: PhysioNet/CinC Challenge 2015 training set (750 real ICU alarms, labelled true/false). Target: QEMU x86_64 (or VMware x86_64) running QNX 8.0. Category: **Robotics & Medical**.

### 0.2 Hard deadline and checkpoints (all times US Eastern)
Submission closes **Tue Dec 15, 2026, 2:00 pm ET**. We submit by **12:00 pm ET** (2 h buffer).

| Phase | Name | Must pass its gate by |
|---|---|---|
| P0 | Setup (human-heavy) | Fri Dec 11, 12:00 |
| P1 | Data pipeline | Fri Dec 11, 14:00 |
| P2 | Portable C verifier core + host evaluation | Sat Dec 12, 12:00 |
| P3 | QNX runtime: drivers, verifier, annunciator | Sun Dec 13, 09:00 |
| P4 | Safety: fail-loud tests, SLM, security policy | Sun Dec 13, 20:00 |
| P5 | Ward dashboard + on-target evaluation | Mon Dec 14, 12:00 |
| P6 | *Stretch:* small AI model (only if P5 passed on time) | Mon Dec 14, 16:00 |
| P7 | Packaging: README, evidence map, video | Mon Dec 14, 23:59 |
| P8 | Submit | Tue Dec 15, 12:00 |

If a phase misses its checkpoint, apply the **cut list (§0.6)**. Do not silently borrow time from later phases.

### 0.3 Working rules for the agent
1. Work **only** on the current phase. Do not start the next phase until the current gate passes.
2. At each gate, append an entry to `docs/STATUS.md`: date/time ET, phase, gate checklist with ✅/❌, evidence (command + output excerpt), what is next.
3. Every deviation from this plan goes into `docs/DECISIONS.md` (what, why, who approved). No silent changes.
4. Small commits, one feature each, clear messages (`core: add QRS detector`, `qnx: annunciator hold timer`). One branch + one PR per phase (`p2-core`, `p3-runtime`, …). **The human merges PRs** (merge commit, not squash). Do not merge yourself.
5. If you cannot run `qcc` or reach the QNX target, **say so and hand the human exact commands to run**; do not pretend something ran.
6. Blocked on a QNX-specific problem for more than **45 minutes** → stop, write the problem in `docs/STATUS.md`, use the fallback listed in that phase, or ask the human to post in the QNX Discord.
7. Never claim a test passed without showing its output.

### 0.4 Rules from the hackathon that we must never break
- **No performance measurements of QNX itself, no comparisons with Linux or any other OS.** The QNX Everywhere licence (§4.6(i)) forbids it; organisers confirmed on the Devpost forum. We may publish counts and timings of **our own software** (verdict counts, our own compute time, our own deadline misses, fault-test pass counts). Never write "QNX is faster than…".
- **Do not commit** QNX SDK files, generated QNX system images, or the PhysioNet data. Commit scripts that fetch/build them.
- Repository is **new, public, created during the submission period**, with an open-source licence file (Apache-2.0) detectable in GitHub's About section.
- Build/run instructions must name: **QNX SDP 8.0**, target (**QEMU x86_64** or VMware x86_64), toolchain (**qcc / gcc_ntox86_64**, exact version from `qcc -V`).
- Demo video **< 3:00**, public on YouTube, **no copyrighted music or third-party audio**.
- Credit PhysioNet (ODC-By 1.0): copy the exact citation text from the dataset page into `README.md` and `docs/DATA.md`.
- This is a **research demo, not a medical device**. Say so in README, dashboard footer, and video.

### 0.5 Out of scope (do not build, even if easy)
Multiple beds · real monitor hardware · cloud/backend · logins/auth · mobile app · LLMs or voice · MIMIC or any other dataset · QNX Hypervisor · Raspberry Pi port · SpO2/NIBP threshold alarms · any "mute" button · alarm forwarding to phones · Docker.

### 0.6 Cut list (apply in this order when behind; never cut the "keep" items)
1. P9 codelab (optional, see end).
2. P6 AI model.
3. P4 security policy → fall back to UID check (see P4.4 fallback).
4. P5 live waveforms → event feed + counters only.
5. ABP support → ECG + PPG only.

**Never cut:** fail-loud annunciator · verifier running on QNX · the 750-alarm evaluation numbers · fault-injection test results · the video.

---

## 1. Repository layout (create exactly this in P0/P1)

```
secondlook/
├── LICENSE                     # Apache-2.0
├── README.md
├── .gitignore                  # data/, build/, *.slr, .venv/, qnx image dirs
├── docs/
│   ├── PLAN.md                 # this file, unchanged
│   ├── STATUS.md               # gate log (agent appends)
│   ├── DECISIONS.md            # deviations log
│   ├── DATA.md                 # dataset, citation, conversion format
│   ├── ALGORITHM.md            # verifier rules, parameters, reason codes
│   ├── SAFETY.md               # invariant, failure modes, fault-test table
│   ├── RESULTS.md              # evaluation numbers (ours only)
│   ├── QNX-EVIDENCE.md         # file → QNX API map for judges
│   └── DEMO.md                 # demo playlist + video script
├── tools/                      # host-side Python (uv-managed)
│   ├── pyproject.toml
│   ├── fetch_data.sh
│   ├── convert.py              # WFDB → .slr
│   ├── cv_eval.py              # 5-fold CV driver over the C host CLI
│   ├── train_model.py          # P6 only
│   └── export_model.py         # P6 only → core/model_gen.c
├── core/                       # portable C99, NO QNX headers, NO malloc in verdict path
│   ├── sl_core.h
│   ├── sl_params.h
│   ├── slr.c / slr.h           # .slr reader
│   ├── filt.c                  # IIR filters, moving window
│   ├── qrs.c                   # ECG beat detector
│   ├── pulse.c                 # PPG/ABP beat detector (slope sum)
│   ├── sqi.c                   # signal quality per channel
│   ├── rules.c                 # per-alarm-type rules → verdict + reason
│   ├── model_gen.c             # P6 only (generated)
│   └── tests/
│       ├── test_filters.c
│       ├── test_synthetic.c    # synthetic signals with known beats
│       └── run_tests.sh
├── host/
│   └── sleval_host.c           # host CLI: evaluates .slr files with core/
├── qnx/
│   ├── Makefile                # qcc build of everything below
│   ├── include/sl_proto.h      # messages, pulse codes, shm layouts
│   ├── include/sl_ring.h
│   ├── bedsim/                 # device "driver": resmgr + shm ring + alarm source
│   ├── verifier/
│   ├── annunciator/
│   ├── wardview/               # tiny HTTP + SSE server for the dashboard
│   ├── slinject/               # fault-injection CLI
│   ├── slforge/                # tries to forge a verdict (must be refused)
│   └── sleval/                 # same evaluation as host, run on QNX
├── target/
│   ├── slm-secondlook.xml
│   ├── secondlook.policy       # security policy
│   ├── snippets/               # mkqnximage local/snippets/*.custom
│   ├── install.sh              # scp binaries + data to target
│   └── faults.sh               # on-target fault test suite
└── web/
    └── index.html              # single-file dashboard (no frameworks, no CDN)
```

---

## P0 — Setup (Thu Dec 10 night → Fri Dec 11 12:00 ET)

### Human does
1. Register on Devpost for the QNX Global Hackathon.
2. Create a **new public GitHub repo** `secondlook`; at creation tick "Add a license" → **Apache-2.0**. Add a one-line description.
3. Create a myQNX account, get the **QNX Everywhere** non-commercial licence, install QNX Software Center, install **QNX SDP 8.0**.
   - Ubuntu host: use QEMU (`mkqnximage --type=qemu`).
   - Windows/macOS host: use VMware (`mkqnximage --type=vmware`), per the QNX Quick Start.
4. Build and boot a target:
   ```sh
   source <SDP_DIR>/qnxsdp-env.sh
   mkdir -p ~/qnx-target && cd ~/qnx-target
   mkqnximage --type=qemu --arch=x86_64      # or --type=vmware
   mkqnximage --run                          # add =-h for headless
   mkqnximage --getip                        # note the IP
   ```
5. Hello world: compile with `qcc -o hello hello.c`, `scp hello root@<IP>:/tmp`, run it over ssh.
6. Join the QNX Discord (main support channel).
7. Give the agent: repo access, the target IP, and whether the agent's machine has `qcc` on PATH.

### Agent does
1. Create the repo skeleton (§1), `.gitignore`, `docs/PLAN.md` (this file verbatim), empty `STATUS.md`/`DECISIONS.md`.
2. On the target (or via human), capture into `docs/STATUS.md`: `uname -a`, `qcc -V` output (find the exact x86_64 variant string, expected `gcc_ntox86_64`), and whether `slm`, `secpolpush`, `secpolgenerate` exist on the target (`which slm secpolpush secpolgenerate; ls /proc/boot`).
3. Write `qnx/Makefile` skeleton that builds `hello` with `qcc -V<variant>`; prove it runs on target.

### Gate P0
- [ ] Repo public, Apache-2.0 shown in GitHub About.
- [ ] `hello` built by `qnx/Makefile` runs on the QNX 8.0 target (output pasted in STATUS.md).
- [ ] Tool availability on target recorded (slm / secpol tools present or not).

**Fallback:** if QEMU won't boot on the host, use VMware type. If neither works by Fri 12:00, the human posts in QNX Discord immediately; the agent continues P1/P2 (they are host-only) in the meantime.

---

## P1 — Data pipeline (Fri Dec 11, done by 14:00 ET; can run in parallel with P0)

### Steps
1. `tools/pyproject.toml` with `uv`: `numpy`, `scipy`, `wfdb`, `scikit-learn` (P6 only), `matplotlib` (plots only).
2. `tools/fetch_data.sh`: download the training set from the dataset's Files section (`https://physionet.org/content/challenge-2015/1.0.0/`), e.g. `wget -r -N -c -np https://physionet.org/files/challenge-2015/1.0.0/training/` into `data/raw/`. Idempotent. Never commit `data/`.
3. **Inspect before converting.** Read the `RECORDS` and `ALARMS` files and a few `.hea` headers. Record in `docs/DATA.md`: exact file names, label encoding, channel names seen (e.g. `II`, `V`, `aVR`, `PLETH`, `ABP`, …), how many records per alarm type, true/false counts per type, how many are real-time (`…s`) vs retrospective (`…l`). Do not assume; count.
4. `tools/convert.py` → one `data/slr/<record>.slr` per record. Format (little-endian):
   ```
   magic        char[4] "SLR1"
   version      u16 = 1
   nchan        u16
   fs           u32 = 250
   nsamples     u32
   alarm_sample u32            # sample index of alarm onset (5:00 → 75000); verify from header/ALARMS
   alarm_type   u8             # 1=ASY 2=EBR 3=ETC 4=VTA 5=VFB
   label        u8             # 1=true alarm, 0=false alarm
   reserved     u8[2]
   per channel (nchan times):
     name   char[8]            # NUL-padded
     kind   u8                 # 1=ECG 2=PPG 3=ABP 0=OTHER
     pad    u8[3]
     gain   f32                # adc units per physical unit
     base   f32                # adc baseline
   samples      i16[nsamples][nchan]   # interleaved; INT16_MIN = missing (NaN in source)
   ```
5. `convert.py --check`: re-read every `.slr`, assert counts match `ALARMS`, print a per-type table.

### Gate P1
- [ ] 750 `.slr` files written; `--check` prints the per-type true/false table, pasted into `docs/DATA.md`.
- [ ] Citation text copied exactly from the dataset page into `docs/DATA.md`.

---

## P2 — Portable C verifier core + host evaluation (Fri 14:00 → Sat Dec 12 12:00 ET)

**The C core in `core/` is the only implementation of the algorithm.** Python is only for conversion, CV orchestration and (P6) model training. Do not write a parallel Python version of the rules.

### 2.1 Core API (`core/sl_core.h`)
```c
typedef enum { SL_CONFIRMED = 1, SL_SUSPECT = 2 } sl_verdict_t;
typedef enum { SL_ASY = 1, SL_EBR, SL_ETC, SL_VTA, SL_VFB } sl_alarm_t;

typedef struct {               // one channel window, physical units
    const float *x;            // samples, NAN = missing
    int          n;            // samples in window
    int          kind;         // 1 ECG, 2 PPG, 3 ABP
} sl_chan_t;

typedef struct {
    sl_verdict_t verdict;
    int          reason;       // SL_R_* code (see ALGORITHM.md)
    int          evidence_ch;  // channel index that justified SUSPECT, -1 if none
    float        evidence_hr;  // bpm on that channel
    float        sqi[8];       // per channel
} sl_result_t;

// Uses ONLY data at or before alarm onset (window ends at onset).
// No malloc, no I/O, bounded loops. Caller provides scratch.
int sl_verify(sl_alarm_t type, const sl_chan_t *ch, int nch,
              const sl_params_t *p, void *scratch, size_t scratch_len,
              sl_result_t *out);
```
Window: the **16 s** ending at alarm onset (4000 samples). **Never read data after onset** even for retrospective records (matches the challenge's real-time event).

### 2.2 Algorithm v1 (document every parameter in `core/sl_params.h` and `docs/ALGORITHM.md`)
1. **ECG beats** (`qrs.c`): band-pass 5–15 Hz (fixed IIR coefficients for 250 Hz), derivative, square, 150 ms moving integration, adaptive threshold (simplified Pan-Tompkins), 200 ms refractory.
2. **Pulse beats** (`pulse.c`, PPG and ABP): slope-sum function with a 128 ms window, adaptive threshold, 300 ms refractory.
3. **Signal quality** (`sqi.c`), per channel, 0..1: penalise missing samples, flat segments (> 1 s), saturation/clipping, implausible beat intervals (outside 30–220 bpm), high RR irregularity. For ABP also require pulse pressure ≥ 10 mmHg. A channel is **good** if `sqi ≥ p->sqi_good` (tune in 2.4).
4. **Rules** (`rules.c`). SUSPECT requires evidence from at least one **good** channel; otherwise CONFIRMED with reason `NO_EVIDENCE`.
   - **ASY:** SUSPECT if a good channel has beats throughout the last 10 s with every gap < 3 s.
   - **EBR:** SUSPECT if a good channel's minimum 5-beat HR in the last 10 s ≥ `p->ebr_ok` (start 45 bpm).
   - **ETC:** SUSPECT if at least one channel is good and **all** good channels' maximum 17-beat HR in the last 10 s ≤ `p->etc_ok` (start 130 bpm).
   - **VTA:** SUSPECT only if a good **pulsatile** channel shows a regular pulse < 100 bpm throughout the last 10 s **and** the ECG leads' SQI is low. Otherwise CONFIRMED.
   - **VFB:** SUSPECT only if a good **pulsatile** channel shows sustained, normal-amplitude pulses (no drop > 50%) throughout the last 10 s. Otherwise CONFIRMED.
5. **Reason codes** → human-readable strings for the dashboard, e.g. `"Pulse waveform shows steady beats at 78/min"`, `"Second ECG lead shows normal beats"`, `"No independent signal good enough — alarm confirmed"`.

### 2.3 Host tools
- `host/sleval_host.c`: `sleval_host [--params file] data/slr/*.slr` → one CSV line per record: `record,type,label,verdict,reason,evidence_ch,evidence_hr,compute_us`. Plus a summary: TP/FN/FP/TN per type and overall, challenge score `(TP+TN)/(TP+TN+FP+5·FN)`, where "positive" = alarm sounded (CONFIRMED) and the label says whether that was right.
- `core/tests/`: synthetic signals with known beat times (sine-pulse trains, flatlines, noise bursts, NaN gaps); assert detected beats within ±50 ms; assert no malloc in `sl_verify` (link-time wrap or code review note).

### 2.4 Tuning without cheating
- `tools/cv_eval.py`: **5-fold cross-validation, stratified by alarm type, fixed seed 2015**. For each fold, grid-search a *small* grid (`sqi_good`, `ebr_ok`, `etc_ok`, ≤ 60 combos) on the 4 training folds, choosing the combo that **minimises missed true alarms first, then maximises false alarms caught**; apply to the held-out fold. Report pooled held-out results only.
- Time box for tuning: **6 hours**. After that, freeze parameters and move on, whatever the numbers.
- Write `docs/RESULTS.md`: per-type table (true alarms confirmed / missed; false alarms caught / sounded), overall challenge score, and the honest caveat: "750 public records, 5-fold CV, no hidden test set; not clinical validation."

### Gate P2
- [ ] `core/tests/run_tests.sh` passes (output in STATUS.md).
- [ ] `cv_eval.py` produces the pooled held-out table in RESULTS.md.
- [ ] **Missed true alarms (FN) recorded honestly.** Target FN = 0; if > 0, list each record and why in RESULTS.md. Do not "fix" by tuning on the held-out fold.
- [ ] Final frozen parameters committed in `core/sl_params.h`.

---

## P3 — QNX runtime (Sat 12:00 → Sun Dec 13 09:00 ET)

### 3.1 Processes and who talks to whom (do not change this topology)
```
bedsim(ecg) ──MsgSend ALARM──▶ annunciator          (annunciator replies immediately, always)
verifier    ──MsgSend HELLO{pid,chid} / VERDICT──▶ annunciator  (replies immediately)
annunciator ──MsgSendPulse ALARM(id) / RECHECK(id)──▶ verifier  (pulse: non-blocking)
annunciator ──writes──▶ /sl_events shm ring          (read-only for everyone else)
bedsim(x3)  ──writes──▶ /sl_bed4_<dev> shm rings     (read-only for verifier, wardview, sleval)
slinject    ──devctl──▶ /dev/sl/bed4/<dev>           (bedsim resmgr; fault injection only)
```
**Why this topology (keep it):**
- `name_attach()` creates channels with `_NTO_CHF_UNBLOCK`, so a client waiting on a hung server's reply is **not** freed by its own `TimerTimeout()`. Therefore **the annunciator never blocks on anyone.** It only receives, replies immediately, runs its own timers, and sends non-blocking pulses.
- The annunciator must **not** `name_open()` the verifier: that sends a connect message the verifier must answer, so a hung verifier would block it. Instead the verifier sends `HELLO{pid, chid}` and the annunciator uses `ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0)`, a kernel call that never involves the verifier.
- The verifier needs no name; it creates a plain channel with `ChannelCreate()` and only receives pulses.

### 3.2 `qnx/include/sl_proto.h`
```c
#define SL_ANN_NAME "secondlook_ann"

enum { SL_MSG_ALARM = _IO_MAX + 1, SL_MSG_VERDICT, SL_MSG_HELLO };
enum { SL_PULSE_ALARM = _PULSE_CODE_MINAVAIL, SL_PULSE_HOLD_EXPIRED,
       SL_PULSE_RECHECK, SL_PULSE_ESCALATE };

typedef struct { uint16_t type; uint16_t alarm_type; uint32_t alarm_id;
                 uint64_t onset_ns; uint32_t onset_sample; } sl_alarm_msg_t;
typedef struct { uint16_t type; uint8_t verdict; uint8_t reason;
                 uint32_t alarm_id; int16_t evidence_ch; uint16_t evidence_hr_x10;
                 uint32_t compute_us; } sl_verdict_msg_t;
typedef struct { uint16_t type; uint16_t pad; int32_t pid; int32_t chid; } sl_hello_msg_t;
```
Shared-memory layouts in `sl_ring.h`: a header (`magic`, `fs`, `nchan`, `kind[]`, `write_idx` as a sequence counter, `last_alarm` descriptor) followed by a power-of-two ring of `int16` samples. Single writer, lock-free readers using the sequence counter.

### 3.3 `bedsim` (one binary, launched once per device: `--dev ecg|ppg|abp`)
- Resource manager (`dispatch_create`, `iofunc_func_init`, `resmgr_attach`) at `/dev/sl/bed4/<dev>`:
  - `read()` → one text line of status (`record, t, sqi-ish flags, injected faults`).
  - `devctl()` → fault injection: `LEAD_OFF(seconds)`, `NOISE(seconds)`, `FLATLINE(seconds)`, `LOAD(record, start_sec)`.
- Creates and writes its shm ring `/sl_bed4_<dev>` (mode 0644).
- Streams samples at 250 Hz from a `.slr` file with a periodic `timer_create(CLOCK_MONOTONIC)` + `SIGEV_PULSE` (deliver in 40 ms blocks = 10 samples/tick).
- **Prefill:** on `LOAD(record, start_sec)`, instantly write the 30 s before `start_sec` into the ring, then stream from `start_sec` in real time. (Lets a demo alarm happen ~10 s after loading.)
- The **ecg** instance raises the alarm when the stream reaches `alarm_sample`: write `last_alarm` into its ring header, then `MsgSend` `SL_MSG_ALARM` to the annunciator. bedsim never talks to the verifier.
- Playlist mode: `--playlist file` loads records one after another (`LOAD` at `alarm_sec − 12`).

### 3.4 `verifier`
- `ChannelCreate(0)` for its own channel; `name_open(SL_ANN_NAME)`; send `SL_MSG_HELLO{getpid(), chid}` on start, then loop in `MsgReceivePulse()`.
- On `SL_PULSE_ALARM`: read alarm descriptor from the ecg ring header, copy the 16 s window ending at onset from each available ring into **static** buffers (convert to physical units, `INT16_MIN` → `NAN`), call `sl_verify()`, measure our own compute time with `ClockCycles()`, `MsgSend` a `SL_MSG_VERDICT`.
- On `SL_PULSE_RECHECK` (value = alarm_id): same, but the window is the **latest** 10 s (post-alarm data), used only to decide whether to stay quiet.
- Runs `SCHED_FIFO` priority **40**. No malloc after start-up.
- Test-only hook, enabled by `--fault-hooks` (used in the demo build): on `SIGUSR1` spin forever (simulated hang).

### 3.5 `annunciator` (keep it under ~400 lines; it is the safety-critical part)
- `name_attach(SL_ANN_NAME)`; `SCHED_FIFO` priority **60** (highest of ours); timers deliver pulses at priority 60.
- State per alarm (max 8 slots, static): `HOLDING → LOUD` or `HOLDING → QUIET → (recheck) → QUIET … → LOUD`. The verifier starts as **down** until its first `HELLO`.
- **Sender checks** (defence in depth with the security policy): run bedsim and the verifier under their own UIDs. Accept `ALARM` only from bedsim's UID, and `HELLO` only from the verifier's UID (`ConnectClientInfo()` on the message's `scoid`). Accept `VERDICT` only from the `scoid` that sent the current `HELLO`. Reject anything else with `MsgError(EPERM)`.
- On `SL_MSG_HELLO`: reply, store the `scoid`, `ConnectAttach()` to `{pid, chid}` from the message (side channel), mark the verifier **up**.
- On `SL_MSG_ALARM`: reply immediately. If verifier is **down** → `LOUD` now (reason `VERIFIER_DOWN`). Else `HOLDING`, arm a one-shot 250 ms timer (`SL_PULSE_HOLD_EXPIRED`), and `MsgSendPulse` `SL_PULSE_ALARM` (value = alarm_id) to the verifier.
- On `SL_MSG_VERDICT`: reply immediately. If the slot is `HOLDING` and the verdict is `SUSPECT` → `QUIET`, arm a 10 s `SL_PULSE_ESCALATE` timer. If the verdict is `CONFIRMED` → `LOUD`. If the slot is no longer `HOLDING` → count a **late verdict** and ignore it.
- On `SL_PULSE_HOLD_EXPIRED`: if still `HOLDING` → `LOUD` (reason `NO_VERDICT_IN_TIME`).
- On `SL_PULSE_ESCALATE`: if `QUIET` and total quiet time < 30 s → `MsgSendPulse` `SL_PULSE_RECHECK` to the verifier (pulse, non-blocking), re-arm 10 s; else `LOUD` (reason `MAX_QUIET_REACHED`). A recheck `CONFIRMED` → `LOUD`; a recheck `SUSPECT` keeps it `QUIET`; no recheck answer by the next escalate → `LOUD`.
- On `_PULSE_CODE_DISCONNECT` whose `scoid` is the verifier's → verifier **down**, `ConnectDetach()` the side channel, every `HOLDING`/`QUIET` alarm → `LOUD` now. (Ignore disconnects from other clients such as bedsim; they don't change alarm state.)
- "Sounding" = write an event to `/sl_events` + print a coloured line to the console. (No audio device in QEMU; the dashboard plays the sound.)
- Counters in the event ring header: alarms, loud, quiet, late verdicts, verifier disconnects, max verdict latency observed (our software).

### 3.6 Build and run
- `qnx/Makefile` builds all binaries with `qcc -V<variant from P0> -O2 -Wall -Wextra -Werror`, linking `core/*.c`.
- `target/install.sh <IP>`: scp binaries to `/data/secondlook/bin`, the demo playlist `.slr` files to `/data/secondlook/slr`, `web/index.html` to `/data/secondlook/web`.
- Manual run order for this phase (SLM comes in P4): annunciator → bedsim ×3 → verifier.

### Gate P3
- [ ] End to end on the QNX target: a false asystole record → console shows `QUIET` with a reason; a true asystole record → `LOUD`; verdict latency (ours) printed. Output in STATUS.md.
- [ ] `slay verifier` during a run → the next alarm is `LOUD` with reason `VERIFIER_DOWN` (output in STATUS.md).

**Fallback:** if resmgr work blocks > 45 min, keep the shm rings + pulses and expose fault injection via a simple named channel message instead of devctl; log it in DECISIONS.md.

---

## P4 — Safety: fault tests, SLM, security policy (Sun 09:00 → 20:00 ET)

### 4.1 `target/faults.sh` (runs on the target; prints `PASS`/`FAIL` per test and `N of N passed`)
| ID | Fault | Expected |
|---|---|---|
| F1 | `slay verifier` while an alarm is HOLDING | `LOUD` immediately, reason `VERIFIER_DOWN` |
| F2 | Verifier hung (`kill -USR1`) | `LOUD` at the 250 ms hold expiry, reason `NO_VERDICT_IN_TIME` |
| F3 | Verifier killed, SLM restarts it | `HELLO` received; the next alarm gets a real verdict |
| F4 | PPG bedsim killed | Verifier treats PPG as missing; no SUSPECT based on PPG |
| F5 | `slforge` sends a fake SUSPECT verdict (as the dashboard's type) | Connection refused by the kernel; alarm unaffected |
| F6 | Verdict arrives after hold expiry (inject delay hook) | Ignored, counted as a late verdict; alarm stays `LOUD` |
| F7 | Lead-off injected on ECG during a SUSPECT period; pulse also flat | Recheck → `CONFIRMED` → `LOUD` |
| F8 | CPU hog at priority 30 running the whole time | Zero late verdicts across the playlist (our own counter) |

Run every test **10 times** and record `N of N` in `docs/SAFETY.md`. These are counts of our own software and are publishable. **Do not** report QNX timing or OS comparisons.

### 4.2 SLM (`target/slm-secondlook.xml`)
Components: `annunciator` → `bedsim-ecg`, `bedsim-ppg`, `bedsim-abp` (each `waitfor` its `/dev/sl/bed4/<dev>` path) → `verifier` (depends on annunciator + bedsim-ecg) → `wardview`. `repair = restart` for verifier, bedsim, wardview. Verify element names against the QNX 8.0 `slm` docs before writing. Start SLM from `target/snippets/post_start.custom`.
**Fallback (if `slm` isn't on the image and can't be added within 1 h):** a tiny `slsup` supervisor using `spawn()` + `waitpid()` to restart the verifier. Log it in DECISIONS.md.

### 4.3 Priorities (fixed; document in SAFETY.md)
annunciator 60 · bedsim 50 · verifier 40 · faults hog 30 · wardview 10.

### 4.4 Security policy (`target/secondlook.policy`), time box **3 hours**
- Types: `annunciator_t`, `verifier_t`, `bedsim_t`, `wardview_t`, `inject_t`.
- Allowed channel connects only: `verifier_t→annunciator_t`, `bedsim_t→annunciator_t`, `annunciator_t→verifier_t` (pulses only), `inject_t→bedsim_t`.
- `allow_attach bedsim_t /dev/sl/bed4/...`
- `wardview_t` gets **no** connect to annunciator, verifier or bedsim.
- Launch with `on -T <type>`; push the policy with `secpolpush`. Start from `secpolgenerate` output for the base system, then add our rules. Check the syntax against the QNX 8.0 "Security policy language" page.
- F5 must demonstrate the refusal.

**Fallback (if the policy isn't working by the time box):** rely on the UID sender checks from §3.5 alone, and show F5 as `MsgError(EPERM)` from the annunciator instead of a refused connection. Document it honestly in SAFETY.md and DECISIONS.md.

### Gate P4
- [ ] `faults.sh` → all 8 tests pass 10/10 (output in SAFETY.md).
- [ ] The system boots straight into SecondLook via SLM (or the fallback) after a target reboot.
- [ ] Security policy (or fallback) active and F5 shows the refusal.

---

## P5 — Ward dashboard + on-target evaluation (Sun 20:00 → Mon Dec 14 12:00 ET)

### 5.1 `wardview` (C, on QNX)
- POSIX sockets, port 8080, minimal HTTP/1.1: `GET /` → `web/index.html`; `GET /api/state` → JSON snapshot; `GET /api/stream` → Server-Sent Events at 10 Hz carrying the last 100 ms of each channel decimated to 50 Hz, plus new events from `/sl_events`.
- Reads the shm rings and the event ring **read-only**. Has no channel to anything else.

### 5.2 `web/index.html` (single file, no CDN, works offline)
Layout, top to bottom:
1. Header: "SecondLook · Bed 4 · research demo, not a medical device".
2. Waveforms (canvas): ECG II, ECG V, PLETH, ABP, scrolling, each labelled with its quality (Good / Poor / Missing).
3. Two columns for every alarm: **"What the monitor said"** (e.g. "ASYSTOLE") │ **"What SecondLook did"** (`Sounded` / `Quiet: check ECG leads — pulse shows 78/min` / `Escalated after 30 s`), with time and our verdict latency.
4. Counters: alarms · sounded · quiet notices · late verdicts · verifier restarts.
- Sound via WebAudio: a loud repeating tone for `LOUD`, a single soft chime for `QUIET`. Generated tones only, no audio files.
- Colour + text (never colour alone): red = sounded, amber = quiet, grey = verifier down.

### 5.3 `sleval` on QNX
Same evaluation as `sleval_host`, built with qcc, run on the target over all 750 `.slr` files (copy them to `/data`). The output must be **identical** to the host run (diff the CSVs). This proves the algorithm genuinely runs on QNX.

### 5.4 Demo playlist (`docs/DEMO.md`)
Pick 6 records from the results, preferring retrospective (`…l`) records so rechecks have post-alarm data: two false asystoles (lead problem, pulse visible), one true asystole, one false tachycardia (artifact), one true VT (confirmed), one false bradycardia. Record each record name and the expected outcome.

### Gate P5
- [ ] The dashboard runs from the QNX target in a host browser at `http://<IP>:8080` and shows the playlist live (screenshots in `docs/`).
- [ ] The on-target `sleval` CSV equals the host CSV (`diff` output empty, pasted in STATUS.md).

---

## P6 — *Stretch:* small AI model (Mon 12:00 → 16:00 ET, only if P5 passed on time)
- Features = values `sl_verify` already computes (per-channel SQI, HRs, gaps, amplitude ratios) exported by `sleval_host --features`.
- `train_model.py`: scikit-learn gradient-boosted trees, `max_depth ≤ 3`, `n_estimators ≤ 50`, same 5 folds and seed as P2.
- `export_model.py` → `core/model_gen.c`: constant arrays + fixed-length loops (bounded, deterministic).
- **The model may only make SecondLook louder:** final SUSPECT = rules say SUSPECT **and** model P(false alarm) ≥ τ, with τ chosen on the training folds for zero missed true alarms.
- Keep it only if pooled held-out FN does not increase. Either way, report it honestly in RESULTS.md.

---

## P7 — Packaging (Mon Dec 14, done by 23:59 ET)

### 7.1 README.md sections (in this order)
1. One-line pitch + the 30-second problem (cite Drew et al. 2014, PLOS ONE: 2,558,760 alarms in 31 days, 187 audible alarms per bed per day, 88.8% of arrhythmia alarms false; in 91% of false asystole alarms the beats were visible on another lead).
2. What SecondLook does (the three outcomes + safety invariant).
3. Architecture diagram (ASCII or SVG) with the §3.1 topology.
4. Why a real-time OS (design reasoning only, **no benchmark claims**): bounded hold deadline, priority-ordered timer pulses, isolation of a crashing or hanging verifier, restartable drivers, kernel-enforced policy.
5. Results (link RESULTS.md and SAFETY.md, ours only).
6. **Build & run:** QNX SDP 8.0 · target QEMU x86_64 (or VMware) · toolchain `qcc -V<variant>` (version pasted) · exact commands from a clean clone.
7. QNX evidence (link QNX-EVIDENCE.md).
8. Data credit (exact PhysioNet citation) · licence · "research demo, not a medical device".

### 7.2 `docs/QNX-EVIDENCE.md`
A table mapping each file to the QNX APIs it uses: `name_attach`, `name_open`, `MsgReceive`, `MsgReply`, `MsgSend`, `MsgSendPulse`, `_PULSE_CODE_DISCONNECT`, `timer_create` + `SIGEV_PULSE`, `resmgr_attach`, `iofunc_*`, `devctl`, `shm_open`/`mmap`, `ClockCycles`, `SCHED_FIFO`, SLM config, security policy (`on -T`, `secpolpush`), and the mkqnximage snippets. Also: the video timestamps where each is shown.

### 7.3 Video (human records; < 3:00; script in DEMO.md)
- **0:00–0:20** Generated beeping (our own WebAudio tones, no third-party audio) over the stats. "This sound is a bug."
- **0:20–0:40** The insight: the proof is already in the room (91% of false asystoles).
- **0:40–1:20** Live dashboard on QNX: false asystole → quiet "check leads, pulse 78/min"; true asystole → loud instantly.
- **1:20–1:45** RESULTS.md numbers (ours, CV, honest caveat).
- **1:45–2:25** Faults: kill the verifier → loud; hang the verifier → loud at the deadline; SLM restarts it; forge attempt refused.
- **2:25–2:55** Architecture + why QNX + "research demo, not a medical device". Show `uname -a` on the target once.
Upload to YouTube as public.

### Gate P7
- [ ] A fresh clone builds following the README exactly (the human runs it once).
- [ ] Video is public, under 3:00, with no third-party audio.
- [ ] Every checkbox of the Devpost "one week left" checklist is satisfied.

---

## P8 — Submit (Tue Dec 15; code freeze 09:00 ET, submit by 12:00 ET)
Devpost form: category **Robotics & Medical**; repo URL; YouTube URL; description = README sections 1, 2, 4, 5 plus a "Where to find the QNX connection" paragraph pointing to QNX-EVIDENCE.md and the video timestamps; build instructions (QNX 8.0, target, toolchain). After submitting, open the public page and check every link works logged-out.

---

## P9 — Optional codelab (only if P7 is done by Mon 20:00 ET)
A short tutorial: "Fail-loud supervision on QNX 8.0: timers, pulses and disconnect notifications" (the annunciator pattern, standalone, ~150 lines). Submit as a PR to `github.com/qnx/codelabs` and put the PR URL in the Best Codelab field.
