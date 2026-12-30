#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the race scenario headless in NTSC, PAL and with OpenGL and leaves
# screenshots. The OpenGL run must not change what the emulated machine shows,
# and a savestate must go on exactly like the run it was made in.
# Usage: tests/smoke.sh DISK [OUTDIR]     (INDY89 names the program to test)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
disk=$(realpath "$1")
out=${2:-$(mktemp -d)}
indy89=$(realpath "${INDY89:-$here/../build/indy89}")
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
      shots+=(race1-gl race2-gl wide cockpit clear-mirrors look fov)
      printf '7600 save race.state\n7899 ram race.ram\n' >> script.txt
      printf '0 set cockpit 0\n7900 glshot wide.ppm 1280x720\n7900 set cockpit 1\n7900 glshot cockpit.ppm 1280x720\n' >> script.txt
      printf '7900 set mirror_car 0\n7900 glshot clear-mirrors.ppm 1280x720\n7900 set mirror_car 1\n' >> script.txt
      printf '7900 set look 2\n7900 look 1 0\n7908 glshot look.ppm 1280x720\n' >> script.txt
      printf '7909 set fov 110\n7909 glshot fov.ppm 1280x720\n' >> script.txt
      sort -n -s -o script.txt script.txt
    fi
    timeout 60 "$indy89" "${args[@]}" --script "$script" "$disk"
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
(
  cd "$out/opengl"
  if cmp -s cockpit.ppm clear-mirrors.ppm; then
    echo "FAIL: hiding the car in the mirrors had no effect" >&2
    exit 1
  fi
  # The Escape menu flips between two copies of the same view every two
  # frames. Both must show the same track outside the menu, too.
  printf '10 load race.state\n309 ram loaded.ram\n310 shot loaded.ppm\n310 key Escape\n' > load.txt
  printf '370 glshot pause1.ppm 800x450 smooth\n372 glshot pause2.ppm 800x450 smooth\n373 quit\n' >> load.txt
  timeout 60 "$indy89" --headless --opengl --no-save --script load.txt "$disk"
  cmp race.ram loaded.ram
  cmp race2.ppm loaded.ppm
  cmp pause1.ppm pause2.ppm
)
echo "PASS: screenshots in $out"
