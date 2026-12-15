#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 ]]; then
    echo "Usage: $0 <target-ip> [slr-files...]" >&2
    exit 1
fi

IP="$1"
shift
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SSH_PORT="${QNX_SSH_PORT:-$([[ "$IP" == "127.0.0.1" ]] && echo 2222 || echo 22)}"
SSH_KEY="${QNX_SSH_KEY:-/Users/maverick/qnx-target/qnx_id_ed25519}"

SSH_OPTS=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null)
if [[ -f "${SSH_KEY}" ]]; then
    SSH_OPTS+=(-i "${SSH_KEY}")
fi

ssh -p "${SSH_PORT}" "${SSH_OPTS[@]}" "root@${IP}" \
    "mkdir -p /data/secondlook/bin /data/secondlook/slr /data/secondlook/web"

if compgen -G "${ROOT_DIR}/qnx/bin/*" >/dev/null; then
    scp -P "${SSH_PORT}" "${SSH_OPTS[@]}" "${ROOT_DIR}"/qnx/bin/* "root@${IP}:/data/secondlook/bin/"
fi

if [[ -f "${ROOT_DIR}/web/index.html" ]]; then
    scp -P "${SSH_PORT}" "${SSH_OPTS[@]}" "${ROOT_DIR}/web/index.html" "root@${IP}:/data/secondlook/web/"
fi

scp -P "${SSH_PORT}" "${SSH_OPTS[@]}" \
    "${ROOT_DIR}/target/slm-secondlook.xml" \
    "${ROOT_DIR}/target/faults.sh" \
    "root@${IP}:/data/secondlook/"

if [[ $# -gt 0 ]]; then
    scp -P "${SSH_PORT}" "${SSH_OPTS[@]}" "$@" "root@${IP}:/data/secondlook/slr/"
fi

ssh -p "${SSH_PORT}" "${SSH_OPTS[@]}" "root@${IP}" '
if [ ! -f /data/secondlook/playlist.txt ]; then
    ls /data/secondlook/slr/*.slr > /data/secondlook/playlist.txt 2>/dev/null || true
fi
chmod +x /data/secondlook/faults.sh /data/secondlook/bin/* 2>/dev/null || true
'

echo "[install] Deployed to root@${IP}:/data/secondlook (port ${SSH_PORT})."
