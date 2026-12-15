# SecondLook — Demo Playlist & Video Script

> **Research demo, not a medical device.** All alarms and waveforms come from retrospective ICU recordings in the PhysioNet/CinC Challenge 2015 training set (ODC-By 1.0), replayed through SecondLook on QNX Neutrino 8.0. All video audio uses SecondLook's built-in WebAudio tone generator (no third-party audio).

---

## 1. Live 6-Record Demo Playlist (`/data/secondlook/playlist.txt`)

All 6 records use retrospective (`...l`) PhysioNet Challenge 2015 files so 10 s post-alarm rechecks run on real continuation data. Every outcome below was verified both offline via `/data/secondlook/bin/sleval` (`qnx_frozen.csv`) and live through `bedsim` -> `verifier` -> `annunciator` -> `wardview` (`http://127.0.0.1:8080`).

| # | Record | Monitor Alarm (`alarm_type`) | True Label | Channels Present | Expected & Observed Outcome | Evidence & Rate |
|---|---|---|---|---|---|---|
| 1 | `a163l` | `ASYSTOLE` | False (`0`) | `ECG II`, `ECG V`, `PLETH` | **`QUIET`** (`SUSPECT`, `ASY_BEATS`) | `ev_ch=2` (`PLETH`), `76.9/min` |
| 2 | `a109l` | `ASYSTOLE` | False (`0`) | `ECG II`, `ECG aVF`, `ABP` | **`QUIET`** (`SUSPECT`, `ASY_BEATS`) | `ev_ch=2` (`ABP`), `59.6/min` |
| 3 | `a167l` | `ASYSTOLE` | True (`1`) | `ECG II`, `ECG V`, `PLETH`, `ABP` | **`LOUD`** (`CONFIRMED`, `NO_EVIDENCE`) | `ev_ch=-1` (flat across leads) |
| 4 | `t383l` | `TACHYCARDIA` | False (`0`) | `ECG II`, `ECG V`, `ABP` | **`QUIET`** (`SUSPECT`, `ETC_RATE`) | `ev_ch=2` (`ABP`), `95.4/min` |
| 5 | `v221l` | `VENTRICULAR_TACHYCARDIA` | True (`1`) | `ECG II`, `ECG V`, `PLETH`, `ABP` | **`LOUD`** (`CONFIRMED`, `CONFIRMED_EVENT`) | `ev_ch=-1` |
| 6 | `b331l` | `BRADYCARDIA` | False (`0`) | `ECG II`, `ECG V`, `PLETH`, `ABP` | **`QUIET`** (`SUSPECT`, `EBR_RATE`) | `ev_ch=2` (`PLETH`), `79.6/min` |

> Each `QUIET` record rechecks every 10 s and escalates to `LOUD` (`MAX_QUIET_REACHED`) after 30 s unless triggered onto the next record or resolved.

---

## 2. Quick Live Trigger Commands (for Recording)

Run these over SSH while recording `http://127.0.0.1:8080/` in your browser (click **Audio: Off (Click to Enable)** first so WebAudio alarm tones play cleanly):

```sh
# 1) False ASYSTOLE (a163l) -> QUIET soft chime, PLETH shows 76.9/min
on -T inject_t /data/secondlook/bin/slinject ppg load /data/secondlook/slr/a163l.slr 296.0
on -T inject_t /data/secondlook/bin/slinject abp load /data/secondlook/slr/a163l.slr 296.0
on -T inject_t /data/secondlook/bin/slinject ecg load /data/secondlook/slr/a163l.slr 296.0

# 2) True ASYSTOLE (a167l) -> LOUD repeating horn immediately
on -T inject_t /data/secondlook/bin/slinject ppg load /data/secondlook/slr/a167l.slr 296.0
on -T inject_t /data/secondlook/bin/slinject abp load /data/secondlook/slr/a167l.slr 296.0
on -T inject_t /data/secondlook/bin/slinject ecg load /data/secondlook/slr/a167l.slr 296.0

# 3) Fault demos (show live on wardview + terminal):
slay -f verifier                                  # immediate VERIFIER_DOWN -> LOUD, SLM restarts
kill -USR1 $(pidin -p verifier arg | awk 'NR>1{print $1;exit}')  # hang -> LOUD at 250 ms hold expiry
on -T wardview_t /data/secondlook/bin/slforge     # REFUSED at name_open (uid=1003 errno=1)
```

---

## 3. Video Script (`< 3:00`, YouTube Public)

| Timestamp | Visuals | Narration / Beat (and QNX Evidence Tie-in) |
|---|---|---|
| **0:00 – 0:20** | Dashboard in browser showing `LOUD` WebAudio beeping + Drew et al. (2014) stat overlay (`2,558,760` alarms in 31 days; `88.8%` arrhythmia alarms false). | *"This sound is a bug. An ICU bed averages 187 audible alarms a day, and nearly 9 in 10 arrhythmia alarms are false — causing dangerous alarm fatigue."* |
| **0:20 – 0:40** | Split waveform trace: ECG flatline/noise alongside clean arterial pulse (PLETH / ABP). | *"The proof is already in the room. In 91% of false asystole alarms, real cardiac beats are visible on an independent lead or pulse waveform."* |
| **0:40 – 1:20** | Live **WardView** (`http://127.0.0.1:8080`) on QNX (`docs/wardview-quiet.png`, `docs/wardview-loud.png`). Trigger `a163l` (false asystole) -> amber `QUIET` (`76.9/min` on PLETH, ~5 ms verify); then trigger `a167l` (true asystole) -> red `LOUD` (`NO_EVIDENCE`, horn sounds). | *"Here is SecondLook running live on QNX 8.0. When monitor `a163l` triggers ASYSTOLE, SecondLook reads lock-free shared-memory rings, verifies PLETH beats at 76.9 bpm in ~5 milliseconds, and holds the alarm quiet with a soft advisory. Seconds later on true asystole `a167l`, no independent signal shows beats — it fails LOUD immediately."* |
| **1:20 – 1:45** | Show `docs/RESULTS.md` + `qnx/sleval` parity diff (`0 differences across 750 records`). | *"Across all 750 PhysioNet/CinC 2015 records, 5-fold cross-validation achieves 59.29% challenge score and catches 285/294 true alarms (`FN=6` on frozen thresholds). The exact C99 binary running natively on QNX produces zero differences across all 750 files."* |
| **1:45 – 2:25** | Side-by-side terminal + WardView showing F1/F2/F3/F5: kill `verifier`, hang `verifier`, SLM auto-restart, and `on -T wardview_t slforge` refused (`errno=1`). | *"Now watch fail-loud safety under faults. Kill the verifier mid-hold: QNX delivers `_PULSE_CODE_DISCONNECT` and `annunciator` sounds `LOUD` immediately (`VERIFIER_DOWN`). Hang the verifier with `SIGUSR1`: the priority-60 250 ms timer expires (`NO_VERDICT_IN_TIME`) without blocking. SLM automatically restarts the verifier. And when an untrusted dashboard process tries `slforge`, the immutable QNX security policy refuses `name_open` at kernel level."* |
| **2:25 – 2:55** | Architecture slide (§3.1 non-blocking IPC topology) + terminal showing `uname -a` (`QNX noname 8.0.0 ... x86pc x86_64`) and disclaimer. | *"Priorities 60 > 50 > 40 > 30 > 10 guarantee real-time supervision on QNX Neutrino 8.0 (`uname -a`). Remember: SecondLook is a research demo, not a medical device."* |
