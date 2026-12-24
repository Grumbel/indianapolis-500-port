#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the race scenario headless in NTSC, PAL and with OpenGL and leaves
# screenshots. The OpenGL run must not change what the emulated machine shows.
# Usage: tests/smoke.sh DISK [OUTDIR]     (INDY500 names the program to test)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
disk=$(realpath "$1")
out=${2:-$(mktemp -d)}
indy500=$(realpath "${INDY500:-$here/../build/indy500}")
pids=()
for video in ntsc pal opengl; do
  mkdir -p "$out/$video"
  (
    cd "$out/$video"
    rm -f ./*.ppm
    args=(--headless --no-save --disk-speed 4 --frames 7910)
    [ "$video" = pal ] && args+=(--pal)
    script=$here/scenarios/race.txt
    shots=(question menu race1 race2)
    if [ "$video" = opengl ]; then
      args+=(--opengl)
      sed -E 's/^([0-9]+) shot (race.)\.ppm$/&\n\1 glshot \2-gl.ppm/' "$script" > script.txt
      script=script.txt
      shots+=(race1-gl race2-gl)
    fi
    timeout 60 "$indy500" "${args[@]}" --script "$script" "$disk"
    for shot in "${shots[@]}"; do
      # A blank picture has a single colour.
      [ "$(tail -c +16 "$shot.ppm" | xxd -p -c 3 | sort -u | wc -l)" -ge 4 ] \
        || { echo "FAIL: $video/$shot.ppm is blank" >&2; exit 1; }
    done
  ) & pids+=($!)
done
for pid in "${pids[@]}"; do wait "$pid"; done
for shot in question menu race1 race2; do
  cmp "$out/ntsc/$shot.ppm" "$out/opengl/$shot.ppm"
done
echo "PASS: screenshots in $out"
