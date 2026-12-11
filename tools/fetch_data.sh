#!/usr/bin/env bash
set -euo pipefail

# Idempotently fetch the PhysioNet/CinC Challenge 2015 training set (750 records)
# into data/raw/ from training.zip (resumable curl HTTP Range chunks) and verify SHA256SUMS.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RAW_DIR="${ROOT_DIR}/data/raw"
BASE_URL="https://physionet.org/files/challenge-2015/1.0.0"
ZIP_PATH="${ROOT_DIR}/data/training.zip"

mkdir -p "${RAW_DIR}"

for meta in RECORDS ALARMS SHA256SUMS; do
    if [[ ! -s "${RAW_DIR}/${meta}" ]]; then
        curl -fsSL --retry 3 -o "${RAW_DIR}/${meta}" "${BASE_URL}/training/${meta}"
    fi
done

verify_checksums() {
    (
        cd "${RAW_DIR}"
        if command -v sha256sum >/dev/null 2>&1; then
            sha256sum -c SHA256SUMS --quiet 2>/dev/null
        elif command -v shasum >/dev/null 2>&1; then
            shasum -a 256 -c SHA256SUMS >/dev/null 2>&1
        else
            return 1
        fi
    )
}

if verify_checksums; then
    echo "[fetch_data] All $(wc -l < "${RAW_DIR}/RECORDS" | tr -d ' ') records already verified in ${RAW_DIR}."
    exit 0
fi

echo "[fetch_data] Downloading training.zip via resumable curl Range chunks..."
python3 - "${BASE_URL}/training.zip" "${ZIP_PATH}" <<'PY'
import concurrent.futures
import json
import os
import subprocess
import sys
import threading
import time

url, dst = sys.argv[1], sys.argv[2]
head = subprocess.check_output(
    ["curl", "-fsSIL", "--retry", "3", url],
    text=True,
)
total = 0
accept_ranges = ""
for line in head.splitlines():
    low = line.lower()
    if low.startswith("content-length:"):
        total = int(line.split(":", 1)[1].strip())
    elif low.startswith("accept-ranges:"):
        accept_ranges = line.split(":", 1)[1].strip().lower()

if total <= 0:
    raise RuntimeError("Could not determine training.zip Content-Length")

if accept_ranges != "bytes":
    print("[fetch_data] Server does not support Range; falling back to single curl.", flush=True)
    subprocess.check_call(["curl", "-fL", "--retry", "5", "-C", "-", "-o", dst, url])
    sys.exit(0)

chunk_size = 2 * 1024 * 1024
ranges = [(s, min(s + chunk_size - 1, total - 1)) for s in range(0, total, chunk_size)]
tmp = dst + ".part"
state_path = dst + ".state.json"

done_set = set()
if os.path.exists(tmp) and os.path.exists(state_path) and os.path.getsize(tmp) == total:
    try:
        state = json.loads(open(state_path).read())
        if state.get("total") == total and state.get("chunk_size") == chunk_size:
            done_set = set(state.get("done", []))
    except Exception:
        done_set = set()

if not os.path.exists(tmp) or os.path.getsize(tmp) != total:
    with open(tmp, "wb") as f:
        f.truncate(total)
    done_set = set()

pending = [(idx, rng) for idx, rng in enumerate(ranges) if idx not in done_set]
done_bytes = sum(ranges[i][1] - ranges[i][0] + 1 for i in done_set)
print(
    f"[fetch_data] {len(done_set)}/{len(ranges)} chunks cached "
    f"({done_bytes/(1024*1024):.1f} MiB); fetching {len(pending)} chunks...",
    flush=True,
)

fd = os.open(tmp, os.O_RDWR)
lock = threading.Lock()
t0 = time.time()
session_bytes = 0

def save_state():
    st_tmp = state_path + ".tmp"
    with open(st_tmp, "w") as sf:
        json.dump({"total": total, "chunk_size": chunk_size, "done": sorted(done_set)}, sf)
    os.replace(st_tmp, state_path)

def download_chunk(item):
    global done_bytes, session_bytes
    idx, (start, end) = item
    expected = end - start + 1
    for attempt in range(8):
        try:
            proc = subprocess.run(
                [
                    "curl", "-fsSL",
                    "--connect-timeout", "15",
                    "--max-time", "120",
                    "--speed-limit", "2000",
                    "--speed-time", "20",
                    "-r", f"{start}-{end}",
                    url,
                ],
                capture_output=True,
                check=True,
            )
            data = proc.stdout
            if len(data) != expected:
                raise IOError(f"short read {len(data)} != {expected}")
            os.pwrite(fd, data, start)
            with lock:
                done_set.add(idx)
                done_bytes += expected
                session_bytes += expected
                save_state()
                if len(done_set) == len(ranges) or len(done_set) % 10 == 0:
                    pct = 100.0 * done_bytes / total
                    rate = session_bytes / 1024.0 / max(time.time() - t0, 1e-3)
                    print(
                        f"[fetch_data] {len(done_set)}/{len(ranges)} chunks "
                        f"({done_bytes/(1024*1024):.1f}/{total/(1024*1024):.1f} MiB, {pct:.1f}%, {rate:.0f} KB/s)",
                        flush=True,
                    )
            return
        except Exception as exc:
            if attempt == 7:
                raise RuntimeError(f"chunk {idx} ({start}-{end}) failed: {exc}") from exc
            time.sleep(min(15, 2 ** min(attempt, 3)))

try:
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
        list(pool.map(download_chunk, pending))
finally:
    os.close(fd)

os.replace(tmp, dst)
if os.path.exists(state_path):
    os.remove(state_path)
PY

echo "[fetch_data] Extracting training.zip into ${RAW_DIR}..."
unzip -q -o -j "${ZIP_PATH}" -d "${RAW_DIR}"
rm -f "${ZIP_PATH}"

for meta in RECORDS ALARMS SHA256SUMS; do
    curl -fsSL --retry 3 -o "${RAW_DIR}/${meta}" "${BASE_URL}/training/${meta}"
done

echo "[fetch_data] Verifying SHA-256 checksums..."
if ! verify_checksums; then
    echo "[fetch_data] ERROR: SHA-256 verification failed." >&2
    exit 1
fi

echo "[fetch_data] Done. $(wc -l < "${RAW_DIR}/RECORDS" | tr -d ' ') records verified in ${RAW_DIR}."
