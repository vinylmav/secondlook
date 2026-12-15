# SecondLook — QNX Neutrino 8.0 API & Artifact Evidence Map

> Every file below compiles natively with `qcc -Vgcc_ntox86_64` (QNX SDP 8.0) and runs on `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`.

---

## 1. File-to-QNX API Map

| File | Role | QNX APIs & Kernel Facilities Used | Video Window (`docs/DEMO.md`) |
|---|---|---|---|
| [qnx/annunciator/annunciator.c](file:///Users/maverick/ssa/secondlook/qnx/annunciator/annunciator.c) | Fail-loud safety gatekeeper (`SCHED_FIFO 60`, `annunciator_t`) | `name_attach`, `ConnectAttach(_NTO_SIDE_CHANNEL)`, `ConnectDetach`, `ConnectClientInfo`, `MsgReceive`, `MsgReply`, `MsgError(EPERM)`, `MsgSendPulse`, `_PULSE_CODE_DISCONNECT`, `timer_create(CLOCK_MONOTONIC)` + `SIGEV_PULSE`, `timer_settime`, `sched_setscheduler(SCHED_FIFO, 60)`, `shm_open`/`mmap` (`/sl_events`) | **0:40 – 2:25** (`QUIET`, `LOUD`, `VERIFIER_DOWN`, `NO_VERDICT_IN_TIME`, `slforge` refusal) |
| [qnx/bedsim/bedsim.c](file:///Users/maverick/ssa/secondlook/qnx/bedsim/bedsim.c) | 3x sensor drivers (`ecg`, `ppg`, `abp`, `SCHED_FIFO 50`, `bedsim_t`, UID `1001`) | `dispatch_create`, `resmgr_attach(/dev/sl/bed4/<dev>)`, `iofunc_func_init`, `iofunc_attr_init`, `iofunc_read_verify`, `iofunc_devctl_default`, `pulse_attach`, `dispatch_block`/`dispatch_handler`, `timer_create` + `SIGEV_PULSE` (40 ms tick), `name_open`, `MsgSend(SL_MSG_ALARM)`, `shm_open`/`mmap`, `sched_setscheduler(SCHED_FIFO, 50)`, `setuid(1001)` | **0:40 – 2:25** (live 250 Hz playback + `lead-off` / `flatline` faults) |
| [qnx/verifier/verifier.c](file:///Users/maverick/ssa/secondlook/qnx/verifier/verifier.c) | Signal verifier (`SCHED_FIFO 40`, `verifier_t`, UID `1002`) | `ChannelCreate(0)`, `name_open`, `MsgSend(SL_MSG_HELLO, SL_MSG_VERDICT)`, `MsgReceivePulse`, `ClockCycles()` (`SYSPAGE_ENTRY(qtime)->cycles_per_sec`), `shm_open(O_RDONLY)`/`mmap(PROT_READ)` (`/sl_bed4_*`), `sched_setscheduler(SCHED_FIFO, 40)`, `setuid(1002)` | **0:40 – 2:25** (sub-15 ms verification, F1 kill, F2 `SIGUSR1` hang, F3 restart) |
| [qnx/wardview/wardview.c](file:///Users/maverick/ssa/secondlook/qnx/wardview/wardview.c) | Read-only HTTP/1.1 + 10 Hz SSE telemetry server (`SCHED_FIFO 10`, `wardview_t`, UID `1003`) | `shm_open(O_RDONLY)`/`mmap(PROT_READ)` (`/sl_events`, `/sl_bed4_*`), `io-sock` POSIX sockets (`socket`, `bind`, `listen`, `accept`, `poll`, `send`, `recv`), `sched_setscheduler(SCHED_FIFO, 10)`, `setuid(1003)` | **0:40 – 1:20**, **1:45 – 2:25** (`http://127.0.0.1:8080` live waveforms & alarm log) |
| [qnx/slinject/slinject.c](file:///Users/maverick/ssa/secondlook/qnx/slinject/slinject.c) | Fault injector & event inspector (`inject_t`) | `open("/dev/sl/bed4/<dev>")`, `devctl()` (`SL_DCMD_LEAD_OFF`, `SL_DCMD_NOISE`, `SL_DCMD_FLATLINE`, `SL_DCMD_LOAD`), `shm_open(O_RDONLY)`/`mmap(PROT_READ)` (`/sl_events`) | **0:40 – 1:20**, **1:45 – 2:25** (record switching + fault injection) |
| [qnx/slforge/slforge.c](file:///Users/maverick/ssa/secondlook/qnx/slforge/slforge.c) | Security boundary proof (F5 forgery attempt as `wardview_t`) | `setgid`/`setuid(1003)`, `name_open("secondlook_ann")`, `MsgSend(SL_MSG_VERDICT)` -> refused by kernel (`errno=1: Operation not permitted`) | **1:45 – 2:25** (`on -T wardview_t /data/secondlook/bin/slforge`) |
| [qnx/sleval/sleval.c](file:///Users/maverick/ssa/secondlook/qnx/sleval/sleval.c) | Offline QNX 750-record verification harness | `clock_gettime(CLOCK_MONOTONIC)` + QNX C99 runtime matching `host/sleval_host.c` bit-for-bit (`0` diffs across 750 files) | **1:20 – 1:45** (`sleval` QNX vs host 750-record parity) |
| [target/slm-secondlook.xml](file:///Users/maverick/ssa/secondlook/target/slm-secondlook.xml) | QNX System Launch & Monitor dependency graph | `slm` (`<SLM:system>`, `<SLM:component>`, `<SLM:depend>`, `<SLM:waitfor wait="pathname">`, `<SLM:type>`, `<SLM:repair>restart</SLM:repair>`) | **1:45 – 2:25** (automatic restart after `slay -f verifier` + cold boot) |
| [target/secondlook.policy](file:///Users/maverick/ssa/secondlook/target/secondlook.policy) | Immutable security policy (`secpol=secure`) | `secpolgenerate` baseline + `allow_attach`, `channel_connect`, `nonroot`, `setuid`/`setgid`, `priority`, `connection`; compiled into `/proc/boot/secpol.bin` via `mkqnximage --secpol=secure --policy=...` (runtime push via `secpolpush` during development) | **1:45 – 2:25** (`on -T wardview_t` refusal) |
| [target/snippets/post_start.custom](file:///Users/maverick/ssa/secondlook/target/snippets/post_start.custom) | `mkqnximage` local boot snippet | Starts SLM at boot (`on -T slm_t /proc/boot/slm -n /dev/slm_secondlook -r restart -R 120/min -V /data/secondlook/slm-secondlook.xml`) | **2:25 – 2:55** (`uname -a` & cold boot into SLM) |

---

## 2. Target Verification Environment

- **Target OS:** `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` (QEMU `x86_64`, `-smp 2`, 2 GB RAM, `mkqnximage --type=qemu --arch=x86_64 --slm=yes --secpol=secure`)
- **Compiler Toolchain:** `qcc -Vgcc_ntox86_64` (`12.2.0,gcc_ntox86_64`) inside QNX SDP 8.0
- **Dashboard & SSH Ports:** Guest `:22` -> Host `127.0.0.1:2222`, Guest `:8080` -> Host `127.0.0.1:8080`
