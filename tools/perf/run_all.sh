#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# usage: run_all.sh CORE OUTDIR FRAMES [extra diff args...]
set -u
if [ "$#" -lt 3 ]; then
  echo "usage: $0 CORE OUTDIR FRAMES [extra diff args...]" >&2
  exit 2
fi
cd "$(dirname "$0")"
CORE=$1; OUT=$2; FRAMES=$3; shift 3
if [ -z "${FUNACAN_SYSTEM:-}" ] || [ -z "${FUNACAN_ROMS:-}" ]; then
  echo "set FUNACAN_SYSTEM (BIOS directory) and FUNACAN_ROMS (ROM directory)" >&2
  exit 2
fi
SYS=$FUNACAN_SYSTEM
ROMS=$FUNACAN_ROMS
mkdir -p "$OUT"

shopt -s nullglob
roms=("$ROMS"/*.bin)
if [ "${#roms[@]}" -eq 0 ]; then
  echo "no .bin files found in $ROMS" >&2
  exit 2
fi

pids=()
failed=0
for rom in "${roms[@]}"; do
  name=$(basename "$rom" .bin)
  out="$OUT/${name}.bin"
  ./diff "$CORE" "$rom" "$FRAMES" "$out" "system=$SYS" "$@" > "$OUT/${name}.txt" 2> "$OUT/${name}.err" &
  pids+=("$!")
  if [ "${#pids[@]}" -ge 6 ]; then
    for pid in "${pids[@]}"; do
      wait "$pid" || failed=1
    done
    pids=()
  fi
done
if [ "${#pids[@]}" -gt 0 ]; then
  for pid in "${pids[@]}"; do
    wait "$pid" || failed=1
  done
fi

if [ "$failed" -ne 0 ]; then
  echo "failed: $OUT" >&2
  exit 1
fi
echo "done: $OUT"
