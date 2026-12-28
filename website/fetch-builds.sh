#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# fetch-builds.sh DIR
#
# Fill DIR with the newest build of every target, in the layout
# assemble.sh reads: versions/<target>.json, which names the target's
# download in "file", that file in DIR, and wasm/ (the unpacked browser
# edition).
#
# Builds come from the rolling `continuous` release of indy89/indy89
# (publish-build.sh), where each target is replaced only when its own
# build succeeds. A target the release lacks (or that fails to download)
# is copied from the live site instead, so one missing build never takes
# the other downloads offline. A target neither place has fails this
# script: deploying would drop a download the previous site still served.
#
# from_release and from_site are used as the condition of an if, which
# disables set -e for the whole call. Every step checks its own status.
set -euo pipefail

dir=$1
release=${INDY_RELEASE:-https://github.com/indy89/indy89/releases/download/continuous}
site=${INDY_SITE:-https://indy89.github.io}
mkdir -p "$dir/versions"

get() { curl -fsSL --retry 3 --retry-delay 2 -o "$2" "$1"; }

# target  file name before <target>.json had "file"  its live-site path then
# (the program was still called indy500)
targets=(
  "win64 indy500-win64.zip    downloads/indy500-win64.zip"
  "r36s  indy500.zip          downloads/r36s/indy500.zip"
  "wasm  indy500-wasm.tar.gz  wasm/"
)

# Write the file name into a version record that predates "file".
with_file() { jq --arg f "$2" '.file //= $f' "$1" > "$1.tmp" && mv "$1.tmp" "$1"; }

fail() { rm -rf "$1"; return 1; }

from_release() {
  local target=$1 legacy=$2 tmp asset
  tmp=$(mktemp -d) || return 1
  if ! get "$release/$target.json" "$tmp/$target.json"; then fail "$tmp"; return; fi
  if ! with_file "$tmp/$target.json" "$legacy"; then fail "$tmp"; return; fi
  asset=$(jq -r '.file // empty' "$tmp/$target.json") || { fail "$tmp"; return; }
  if [ -z "$asset" ] || ! get "$release/$asset" "$tmp/$asset"; then fail "$tmp"; return; fi
  if [ "$target" = wasm ]; then
    mkdir "$tmp/wasm" || { fail "$tmp"; return; }
    if ! tar -C "$tmp/wasm" -xzf "$tmp/$asset"; then
      chmod -R u+w "$tmp" || true
      fail "$tmp"
      return
    fi
    chmod -R u+w "$tmp/wasm" || { fail "$tmp"; return; }
    # A build from before the rename ships indy500.js and indy500.wasm.
    if [ ! -s "$tmp/wasm/index.html" ] || ! wasm_page "$tmp/wasm"; then fail "$tmp"; return; fi
    if [ -d "$dir/wasm" ]; then
      chmod -R u+w "$dir/wasm" || true
      rm -rf "$dir/wasm" || { fail "$tmp"; return; }
    fi
    if ! mv "$tmp/wasm" "$dir/wasm"; then fail "$tmp"; return; fi
  else
    if ! mv "$tmp/$asset" "$dir/$asset"; then fail "$tmp"; return; fi
  fi
  if ! mv "$tmp/$target.json" "$dir/versions/$target.json"; then fail "$tmp"; return; fi
  rm -rf "$tmp"
}

# The page is indy89.js and indy89.wasm, or indy500.js and indy500.wasm.
wasm_page() {
  local d=$1 base
  for base in indy89 indy500; do
    if [ -s "$d/$base.js" ] && [ -s "$d/$base.wasm" ]; then return 0; fi
  done
  return 1
}

# The live site serves downloads/<file> (r36s: downloads/r36s/<file>).
# Sites from before "file", and from before the rename, use the legacy path.
from_site() {
  local target=$1 legacy=$2 path=$3 json=$dir/versions/$1.json file tmp f
  if ! get "$site/downloads/versions/$target.json" "$json"; then
    rm -f "$json"
    return 1
  fi
  if ! with_file "$json" "$legacy"; then
    rm -f "$json"
    return 1
  fi
  if [ "$target" = wasm ]; then
    tmp=$(mktemp -d) || { rm -f "$json"; return 1; }
    mkdir -p "$tmp/wasm" || { rm -rf "$tmp"; rm -f "$json"; return 1; }
    if ! get "$site/wasm/index.html" "$tmp/wasm/index.html"; then
      rm -rf "$tmp"
      rm -f "$json"
      return 1
    fi
    local base got=""
    for base in indy89 indy500; do
      if get "$site/wasm/$base.js" "$tmp/wasm/$base.js" \
          && get "$site/wasm/$base.wasm" "$tmp/wasm/$base.wasm"; then
        get "$site/wasm/$base.html" "$tmp/wasm/$base.html" || rm -f "$tmp/wasm/$base.html"
        got=$base
        break
      fi
      rm -f "$tmp/wasm/$base.js" "$tmp/wasm/$base.wasm"
    done
    if [ -z "$got" ]; then
      rm -rf "$tmp"
      rm -f "$json"
      return 1
    fi
    if [ -d "$dir/wasm" ]; then
      chmod -R u+w "$dir/wasm" || true
      rm -rf "$dir/wasm" || { rm -rf "$tmp"; rm -f "$json"; return 1; }
    fi
    if ! mv "$tmp/wasm" "$dir/wasm"; then
      rm -rf "$tmp"
      rm -f "$json"
      return 1
    fi
    rm -rf "$tmp"
    return 0
  fi
  file=$(jq -r '.file // empty' "$json") || { rm -f "$json"; return 1; }
  if [ -z "$file" ]; then
    rm -f "$json"
    return 1
  fi
  if [ "$target" = r36s ]; then
    path=downloads/r36s/$file
  elif [ "$file" != "$legacy" ]; then
    path=downloads/$file
  fi
  if ! get "$site/$path" "$dir/$file"; then
    rm -f "$json" "$dir/$file"
    return 1
  fi
}

failed=0
for t in "${targets[@]}"; do
  read -r target legacy path <<<"$t"
  if from_release "$target" "$legacy"; then
    echo "$target: release, $(jq -r .version "$dir/versions/$target.json")"
  elif from_site "$target" "$legacy" "$path"; then
    echo "::warning::$target: not on the release, kept the live site's copy ($(jq -r .version "$dir/versions/$target.json"))"
  else
    echo "::error::$target: neither the release nor the live site has it"
    failed=1
  fi
done
exit $failed
