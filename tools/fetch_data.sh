#!/usr/bin/env bash
set -euo pipefail

# Idempotently fetch the PhysioNet/CinC Challenge 2015 training set (750 records)
# into data/raw/ using curl and verify SHA256SUMS.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RAW_DIR="${ROOT_DIR}/data/raw"
BASE_URL="https://physionet.org/files/challenge-2015/1.0.0/training"

mkdir -p "${RAW_DIR}"

echo "[fetch_data] Downloading metadata files to ${RAW_DIR}..."
for meta in RECORDS ALARMS SHA256SUMS; do
    curl -fsSL --retry 3 -o "${RAW_DIR}/${meta}" "${BASE_URL}/${meta}"
done

# Build list of missing .hea and .mat files from RECORDS
MISSING_LIST="$(mktemp)"
trap 'rm -f "${MISSING_LIST}"' EXIT

while IFS= read -r rec; do
    rec="${rec//$'\r'/}"
    [[ -z "${rec}" ]] && continue
    for ext in hea mat; do
        fname="${rec}.${ext}"
        if [[ ! -s "${RAW_DIR}/${fname}" ]]; then
            printf '%s\n' "${fname}" >> "${MISSING_LIST}"
        fi
    done
done < "${RAW_DIR}/RECORDS"

if [[ -s "${MISSING_LIST}" ]]; then
    TOTAL=$(wc -l < "${MISSING_LIST}" | tr -d ' ')
    echo "[fetch_data] Fetching ${TOTAL} missing record files (parallel=8)..."
    xargs -P 8 -I {} sh -c 'curl -fsSL --retry 3 -o "$1/$2" "$3/$2"' _ "${RAW_DIR}" "{}" "${BASE_URL}" < "${MISSING_LIST}"
else
    echo "[fetch_data] All record files already present."
fi

echo "[fetch_data] Verifying checksums..."
(
    cd "${RAW_DIR}"
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -c SHA256SUMS --quiet
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 -c SHA256SUMS >/dev/null
    else
        echo "[fetch_data] Warning: no sha256sum/shasum found; skipping checksum verification." >&2
    fi
)
echo "[fetch_data] Done. $(wc -l < "${RAW_DIR}/RECORDS" | tr -d ' ') records verified in ${RAW_DIR}."
