#!/usr/bin/env bash
set -euo pipefail
APP="${1:-C:\Windows\System32\mspaint.exe}"
shift || true
HOST="${NT_RAIL_HOST:-192.168.122.40}"
USER="${NT_RAIL_USER:-dev}"
PASS="${NT_RAIL_PASS:-dev}"
DIR="$(cd "$(dirname "$0")" && pwd)"
CLIENT="${NT_RAIL_CLIENT:-$DIR/nt-rail-client}"
VK_HOST="${NT_VK_HOST:-$(command -v nt-vk-host || true)}"
VM="${NT_RAIL_VM:-nt-dev1}"

# Auto-start Linux Vulkan Host Executor (optional, from PenguinTruck/penguin-vgpu)
if [[ -n "$VK_HOST" && -x "$VK_HOST" ]] && ! pgrep -x nt-vk-host >/dev/null 2>&1; then
  nohup "$VK_HOST" --gpu "${NT_VK_GPU:-nvidia}" >/tmp/nt-vk-host.log 2>&1 </dev/null &
fi

# Auto-start Elastic VirtIO Auto-Balloon Daemon if not running
BALLOON="${NT_BALLOON:-$DIR/src/nt_balloon.py}"
if [[ -f "$BALLOON" ]] && ! pgrep -f "nt_balloon.py" >/dev/null 2>&1; then
  nohup python3 "$BALLOON" "$VM" >/tmp/nt-balloon.log 2>&1 </dev/null &
fi

ARGS=(--host "$HOST" --user "$USER" --pass "$PASS" --app "$APP")
if [[ $# -gt 0 ]]; then
  ARGS+=(--cmd "$*")
fi

for attempt in 1 2; do
  set +e
  "$CLIENT" "${ARGS[@]}"
  rc=$?
  set -e
  if [[ $rc -eq 12 && $attempt -eq 1 ]]; then
    echo "[rail.sh] Windows rdpinit closed stale session before handshake; retrying once..." >&2
    sleep 1
    continue
  fi
  exit "$rc"
done
