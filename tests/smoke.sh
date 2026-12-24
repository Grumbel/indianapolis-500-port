#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the race scenario headless in NTSC and PAL and leaves screenshots.
# Usage: tests/smoke.sh DISK [OUTDIR]     (INDY500 names the program to test)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
disk=$(realpath "$1")
out=${2:-$(mktemp -d)}
indy500=$(realpath "${INDY500:-$here/../build/indy500}")
pids=()
for video in ntsc pal; do
  mkdir -p "$out/$video"
  (
    cd "$out/$video"
    rm -f ./*.ppm
    args=(--headless --no-save --disk-speed 4 --frames 7910)
    [ "$video" = pal ] && args+=(--pal)
    timeout 60 "$indy500" "${args[@]}" --script "$here/scenarios/race.txt" "$disk"
    for shot in question menu race1 race2; do
      # A blank picture has a single colour.
      [ "$(tail -c +16 "$shot.ppm" | xxd -p -c 3 | sort -u | wc -l)" -ge 4 ] \
        || { echo "FAIL: $video/$shot.ppm is blank" >&2; exit 1; }
    done
  ) & pids+=($!)
done
for pid in "${pids[@]}"; do wait "$pid"; done
echo "PASS: screenshots in $out"
