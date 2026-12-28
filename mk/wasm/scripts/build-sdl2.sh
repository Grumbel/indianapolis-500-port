#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Static SDL2 and zlib for wasm32, built with Emscripten and without
# downloading a port at build time. Same approach as Kurvenrausch's SDL3.
#
# Env:
#   SDL_SRC   - unpacked SDL 2.30 source (required)
#   ZLIB_SRC  - unpacked zlib source (required)
#   PREFIX    - install prefix (default: $PWD/prefix)
#   NIX_BUILD_CORES / JOBS - parallel jobs
set -euo pipefail

export EM_CACHE="${EM_CACHE:-${TMPDIR:-/tmp}/emcache}"
mkdir -p "$EM_CACHE"

PREFIX="${PREFIX:-$PWD/prefix}"
jobs="${NIX_BUILD_CORES:-${JOBS:-$(nproc)}}"

if [ -z "${SDL_SRC:-}" ] || [ -z "${ZLIB_SRC:-}" ]; then
  echo "error: SDL_SRC and ZLIB_SRC are required" >&2
  exit 1
fi

echo "==> zlib static (wasm32) -> $PREFIX"
cp -a "$ZLIB_SRC" zlib-src
chmod -R u+w zlib-src
emcmake cmake -S zlib-src -B build-zlib \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DBUILD_SHARED_LIBS=OFF \
  -DZLIB_BUILD_TESTING=OFF \
  -DZLIB_BUILD_EXAMPLES=OFF
cmake --build build-zlib --parallel "$jobs"
cmake --install build-zlib

echo "==> SDL2 static (wasm32) -> $PREFIX"
cp -a "$SDL_SRC" SDL2-src
chmod -R u+w SDL2-src
emcmake cmake -S SDL2-src -B build-sdl2 \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DSDL_SHARED=OFF \
  -DSDL_STATIC=ON \
  -DSDL_TEST=OFF \
  -DSDL_TESTS=OFF \
  -DSDL_STATIC_PIC=ON
cmake --build build-sdl2 --parallel "$jobs"
cmake --install build-sdl2

if [ ! -f "$PREFIX/lib/libSDL2.a" ] || [ ! -f "$PREFIX/include/SDL2/SDL.h" ]; then
  echo "error: SDL2 headers or libSDL2.a missing under $PREFIX" >&2
  exit 1
fi
if [ ! -f "$PREFIX/lib/libz.a" ]; then
  echo "error: libz.a missing under $PREFIX" >&2
  exit 1
fi
echo "==> SDL2 and zlib ready under $PREFIX"
