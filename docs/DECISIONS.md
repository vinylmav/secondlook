# SecondLook — Architecture & Plan Decisions

> Every deviation from `docs/PLAN.md` must be recorded here (what, why, who approved) before acting.

## D1 — QNX SDP 8.0 x86_64 Hosting on Apple Silicon macOS (Option A)
- **Date:** 2026-12-11
- **What:** Preserve `QNX SDP 8.0`, target `QEMU x86_64`, and toolchain `qcc -Vgcc_ntox86_64` unchanged from `PLAN.md` §0.4. Run QNX SDP 8.0 host tools (`qcc`, `mkqnximage`) inside an x86_64 Linux environment on macOS ARM64 (e.g., Lima/UTM x86_64 VM or remote Linux x86_64 host) and boot QNX 8.0 via `qemu-system-x86_64`.
- **Why:** The development machine runs `Darwin arm64` (Apple Silicon), where QNX SDP 8.0 host binaries and VMware x86_64 guests do not run natively.
- **Who approved:** Maverick (Option A selected 2026-12-11).
- **Note:** Watch 250 ms hold deadline timings under software QEMU TCG (no KVM on Apple Silicon) during P3/P4; verify our own verifier compute time vs wall-clock timer behavior honestly without benchmarking QNX itself.

## D2 — `tools/fetch_data.sh` Resumable `curl` Range Fetch
- **Date:** 2026-12-11
- **What:** Use `curl` parallel HTTP Range downloads of PhysioNet's `training.zip` with per-chunk state checkpointing and `SHA256SUMS` verification instead of `wget -r`.
- **Why:** `wget` is not installed on macOS by default, `PLAN.md` P1.2 specifies `wget` as an example (`e.g.`), and PhysioNet throttles single streams to ~60 KB/s; chunked resumable download avoids restarting on sleep/timeouts while verifying identical `SHA256SUMS` integrity.
- **Who approved:** Agent (implementation detail within `PLAN.md` P1.2).
