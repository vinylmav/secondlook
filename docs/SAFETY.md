# SecondLook — Safety Architecture & Fault-Injection Report

> **Research demo, not a medical device.** This document records SecondLook's fail-loud safety design, process isolation, and observed fault-injection counts on QNX Neutrino 8.0. All measurements below are counts and latencies of our own software — not QNX timing benchmarks or OS comparisons.

---

## 1. Core Safety Invariant

**Silence is a privilege, not the default.** When any monitor alarm arrives:
1. It enters `HOLDING` for at most **250 ms** (`SL_HOLD_NS = 250,000,000 ns`).
2. Only an explicit `SL_SUSPECT` verdict from the authenticated `verifier` within that 250 ms window may transition an alarm to `QUIET`.
3. Every `QUIET` alarm arms a **10 s** `SL_PULSE_ESCALATE` timer (`SL_RECHECK_S = 10`) for post-alarm re-verification (`SL_PULSE_RECHECK`) and escalates to `LOUD` unconditionally after **30 s** (`SL_MAX_QUIET_NS = 29.5 s` + final check) or whenever post-alarm evidence disappears.
4. Any fault — `verifier` down, hung, crashed, late verdict, missing channel, stale stream heartbeat (`> 400 ms`), lead-off, or invalid descriptor — forces an immediate transition to **`LOUD`**.

### Non-Blocking IPC Topology

The `annunciator` never performs a synchronous `MsgSend()` or `name_open()` to the `verifier`:
- `verifier` connects to `/dev/name/local/secondlook_ann` and sends `SL_MSG_HELLO{pid, chid}`.
- `annunciator` stores the verified `scoid` and calls `ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0)` (a pure kernel call that cannot block on a hung verifier).
- `annunciator` dispatches verification requests solely via non-blocking `MsgSendPulse()` (`SL_PULSE_ALARM`, `SL_PULSE_RECHECK`).
- If `verifier` exits or crashes, the kernel delivers `_PULSE_CODE_DISCONNECT` for `verifier`'s `scoid`, causing `annunciator` to force all `HOLDING` and `QUIET` slots to `LOUD` (`VERIFIER_DOWN`).
- `verifier` reads `/sl_bed4_ecg`, `/sl_bed4_ppg`, `/sl_bed4_abp` lock-free from `/dev/shmem` (`O_RDONLY`, `PROT_READ`) and checks each ring's monotonic `heartbeat_ns` (`<= 400 ms`) without ever connecting to `bedsim`.

---

## 2. Real-Time Priority Hierarchy

| Priority (`SCHED_FIFO`) | Process | Type (`secpol`) | UID | Role |
|---|---|---|---|---|
| **60** | `annunciator` | `annunciator_t` | `0` | Safety gatekeeper, hold/escalate timers, `/sl_events` writer |
| **50** | `bedsim` (`ecg`, `ppg`, `abp`) | `bedsim_t` | `1001` | 40 ms (250 Hz) sensor ring streamer + devctl fault target |
| **40** | `verifier` | `verifier_t` | `1002` | Lock-free DSP signal verifier (`core/`), zero post-init `malloc` |
| **30** | Fault CPU hog (`faults.sh` F8) | root test proc | `0` | Competing busy loop (`on -p 30f /proc/boot/ksh`) |
| **10** | `wardview` | `wardview_t` | `1003` | Read-only HTTP/SSE ward dashboard (lowest SecondLook priority) |

Because `annunciator` (60) > `bedsim` (50) > `verifier` (40) > fault hog (30) > `wardview` (10), a priority-30 busy loop or dashboard traffic cannot preempt alarm supervision, sensor streaming, or verification.

---

## 3. Fault-Injection Suite (`target/faults.sh --iters 10`)

Every fault scenario F1–F8 was run **10 consecutive times** on the QNX 8.0 QEMU `x86_64` target with `secpol=secure` and SLM active:

| ID | Fault Scenario | Injection Mechanism | Expected Fail-Loud Behaviour | Result |
|---|---|---|---|---|
| **F1** | `verifier` killed while alarm is `HOLDING` | `kill -HUP` (150 ms hook) + `slay -f verifier` | Immediate `LOUD`, reason `VERIFIER_DOWN` | **10 of 10** |
| **F2** | `verifier` hung indefinitely | `kill -USR1` (spin loop hook) | `LOUD` on 250 ms hold expiry, `NO_VERDICT_IN_TIME` | **10 of 10** |
| **F3** | `verifier` killed and restarted by SLM | `slay -f verifier` -> wait SLM restart + `HELLO` | SLM restarts `verifier`; next alarm gets real `ASY_BEATS` | **10 of 10** |
| **F4** | `bedsim-ppg` stopped on a PPG-only record (`a439l`) | `slmctl -n /dev/slm_secondlook "stop bedsim-ppg"` | Stale `heartbeat_ns` (`> 400 ms`) rejected; `NO_EVIDENCE` -> `LOUD` | **10 of 10** |
| **F5** | Forged `SUSPECT` verdict from `wardview_t` (`uid=1003`) | `on -T wardview_t /data/secondlook/bin/slforge` | Kernel refuses `name_open` (`EPERM`); `/sl_events` unchanged | **10 of 10** |
| **F6** | Verdict arrives after 250 ms hold deadline | `kill -USR2` (320 ms delay hook) | Hold expires -> `LOUD` (`NO_VERDICT_IN_TIME`); late verdict dropped & `late++` | **10 of 10** |
| **F7** | ECG lead-off + pulse flatline injected during `QUIET` | `slinject ecg lead-off 15` + `ppg/abp flatline 15` | 10 s recheck detects loss of evidence -> escalates `LOUD` (`NO_EVIDENCE`) | **10 of 10** |
| **F8** | Priority-30 FIFO CPU hog during verification | `on -p 30f /proc/boot/ksh -c 'while true; do :; done'` | Verifier runs preemptively (`ASY_BEATS`); `late` counter unchanged (`+0`) | **10 of 10** |

**Overall fault suite result:** **`80 of 80 passed`** (`/data/secondlook/faults.sh --iters 10`).

---

## 4. QNX System Launch & Monitor (`slm`) Auto-Start

SecondLook launches automatically at boot via [target/snippets/post_start.custom](file:///Users/maverick/ssa/secondlook/target/snippets/post_start.custom):
```sh
on -T slm_t /proc/boot/slm -n /dev/slm_secondlook -r restart -R 120/min -V /data/secondlook/slm-secondlook.xml
```
[target/slm-secondlook.xml](file:///Users/maverick/ssa/secondlook/target/slm-secondlook.xml) enforces startup ordering and automatic `restart` recovery (`<SLM:repair>restart</SLM:repair>`):
1. `annunciator` attaches `/dev/name/local/secondlook_ann` (`annunciator_t`).
2. `bedsim-ecg`, `bedsim-ppg`, `bedsim-abp` depend on `annunciator` and publish `/dev/sl/bed4/{ecg,ppg,abp}` (`bedsim_t`, `uid=1001`).
3. `verifier` depends on `annunciator` and `bedsim-ecg` (`verifier_t`, `uid=1002`).
4. `wardview` depends on `annunciator` (`wardview_t`, `uid=1003`).

Cold-boot verification (`slmctl -n /dev/slm_secondlook "active -v"` immediately after QEMU reboot):
```text
annunciator  /data/secondlook/bin/annunciator  ACTIVE    INITIALIZED  225303
bedsim-ecg   /data/secondlook/bin/bedsim       ACTIVE    INITIALIZED  245780
bedsim-ppg   /data/secondlook/bin/bedsim       ACTIVE    INITIALIZED  245781
bedsim-abp   /data/secondlook/bin/bedsim       ACTIVE    INITIALIZED  245782
verifier     /data/secondlook/bin/verifier     ACTIVE    INITIALIZED  245785
wardview     /data/secondlook/bin/wardview     ACTIVE    INITIALIZED  245784
```

---

## 5. Immutable Security Policy (`secpol=secure`) & UID Defence-in-Depth

The image is built with `mkqnximage --secpol=secure --policy=.../target/secondlook.policy`, locking `/proc/boot/secpol.bin` as immutable at boot. Rules in [target/secondlook.policy](file:///Users/maverick/ssa/secondlook/target/secondlook.policy):
- `annunciator_t` attaches `/dev/name/local/secondlook_ann`, connects only to `verifier_t` (side-channel pulses via `connection` ability), `devb_t`, `slogger2_t`.
- `bedsim_t` (UID `1001`) attaches `/dev/sl/bed4/{ecg,ppg,abp}` and connects only to `annunciator_t`, `devb_t`, `slogger2_t`.
- `verifier_t` (UID `1002`) connects only to `annunciator_t`, `devb_t`, `slogger2_t` (zero connection to `bedsim_t`; reads `/dev/shmem` rings `O_RDONLY`).
- `wardview_t` (UID `1003`) connects only to `io_sock_t`, `devb_t`, `slogger2_t` — **zero `channel_connect` ability to `annunciator_t`, `verifier_t`, or `bedsim_t`**.
- `inject_t` connects only to `bedsim_t` for fault injection.

Even in addition to kernel channel denial, `annunciator` calls `ConnectClientInfo()` on every `MsgReceive()` and rejects unexpected UIDs/`scoid`s with `MsgError(EPERM)`.

Live F5 verification after reboot:
```text
# uname -a && on -T wardview_t /data/secondlook/bin/slforge
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
REFUSED at name_open (uid=1003 errno=1: Operation not permitted)
```
