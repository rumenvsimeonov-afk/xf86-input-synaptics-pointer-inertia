#!/usr/bin/env bash
set -euo pipefail

DEVICE="${1:-}"
OUTDIR="${2:-$HOME/input-diagnostics}"
mkdir -p "$OUTDIR"

if [[ -z "$DEVICE" ]]; then
  DEVICE="$(xinput list --name-only |
    while IFS= read -r name; do
      if xinput list-props "$name" 2>/dev/null |
         grep -q "Synaptics Pointer Inertia State Dump"; then
        printf '%s\n' "$name"
        break
      fi
    done)"
fi

if [[ -z "$DEVICE" ]]; then
  echo "No touchpad with Synaptics Pointer Inertia State Dump property found." >&2
  exit 1
fi

STAMP="$(date +%Y%m%d_%H%M%S)"
OUT="$OUTDIR/pointer-inertia-state-$STAMP.log"

xinput set-prop "$DEVICE" "Synaptics Pointer Inertia State Dump" 1
xinput set-prop "$DEVICE" "Synaptics Pointer Inertia State Dump" 0
sleep 0.2

{
  echo "wall=$(date '+%F %T %z')"
  echo "device=$DEVICE"
  echo
  if [[ -r /var/log/Xorg.0.log ]]; then
    grep "Pointer inertia snapshot" /var/log/Xorg.0.log | tail -n 40
  else
    journalctl --user -b --no-pager 2>/dev/null |
      grep "Pointer inertia snapshot" | tail -n 40 || true
    journalctl -b --no-pager 2>/dev/null |
      grep "Pointer inertia snapshot" | tail -n 40 || true
  fi
} > "$OUT"

echo "$OUT"
