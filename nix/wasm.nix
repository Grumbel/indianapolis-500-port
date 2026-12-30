# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

# The WebAssembly build: the game compiled with Emscripten into a web page
# (index.html / indy89.html, indy89.js, indy89.wasm). SDL3 and zlib are
# built from source so nothing is downloaded during the build. The page asks
# for the game disk; it is not part of the package. Drawing is WebGL 2,
# which is OpenGL ES 3.0.
#
#   nix build .#indy89-wasm   the site, in result/
#   nix run .#indy89-wasm     serve it locally and open a browser

{ pkgs
, version
, source
, sdlSrc
, sdlVersion
, zlibSrc
}:

let
  emscripten = pkgs.emscripten;

  # Emscripten writes to its cache; start from the prebuilt one in the
  # store (libc, libc++ ...) instead of building those again.
  setupEmCache = name: ''
    export EM_CACHE="$TMPDIR/emcache-${name}"
    cp -r ${emscripten}/share/emscripten/cache "$EM_CACHE"
    chmod -R u+w "$EM_CACHE"
  '';

  # Static SDL3 and zlib for wasm32, installed in one prefix.
  sdl3Wasm = pkgs.stdenv.mkDerivation {
    pname = "sdl3-wasm";
    version = sdlVersion;
    dontUnpack = true;
    dontConfigure = true;
    dontUseCmakeConfigure = true;
    nativeBuildInputs = [ emscripten pkgs.cmake pkgs.python3 ];
    env = {
      SDL_SRC = "${sdlSrc}";
      ZLIB_SRC = "${zlibSrc}";
    };
    buildPhase = ''
      runHook preBuild
      ${setupEmCache "sdl3"}
      PREFIX=$PWD/prefix bash ${source}/mk/wasm/scripts/build-sdl3.sh
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      mkdir -p $out
      cp -a prefix/. $out/
      runHook postInstall
    '';
    dontStrip = true; # the host's strip does not know wasm objects
    meta = {
      description = "Static SDL3 and zlib for wasm32-emscripten";
      license = pkgs.lib.licenses.zlib;
      platforms = pkgs.lib.platforms.linux;
    };
  };

  indy89Wasm = pkgs.stdenv.mkDerivation {
    pname = "indy89-wasm";
    inherit version;
    src = source;
    dontConfigure = true;
    dontUseCmakeConfigure = true;
    nativeBuildInputs = [ emscripten pkgs.cmake pkgs.python3 ];
    buildPhase = ''
      runHook preBuild
      ${setupEmCache "indy89"}
      emcmake cmake -S . -B build \
        -DCMAKE_BUILD_TYPE=Release \
        -DPROJECT_VERSION_FULL='${version}' \
        -DCMAKE_INSTALL_PREFIX=$out \
        -DSDL3_ROOT=${sdl3Wasm} \
        -DZLIB_ROOT=${sdl3Wasm} \
        -DINDY89_GLES=ON \
        -DINDY89_OPENXR=OFF \
        -DBUILD_TESTING=OFF
      cmake --build build --parallel ''${NIX_BUILD_CORES:-1}
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      cmake --install build
      cp --no-preserve=mode ${../data/icons/indy89-64.png} $out/icon.png
      runHook postInstall
    '';
    dontStrip = true;
    meta = {
      description = "Indianapolis 500: Spec-89 as a web page (WebAssembly)";
      license = pkgs.lib.licenses.gpl3Plus;
      platforms = pkgs.lib.platforms.linux;
    };
  };

  serveApp = {
    type = "app";
    program = toString (pkgs.writeShellScript "indy89-wasm-serve" ''
      export PKG=${indy89Wasm}
      export PATH=${pkgs.python3}/bin:${pkgs.xdg-utils}/bin:$PATH
      exec bash ${source}/mk/wasm/scripts/serve.sh "$@"
    '');
    meta.description = "Serve the WebAssembly build of Indianapolis 500: Spec-89 and open it in a browser";
  };

in {
  inherit sdl3Wasm indy89Wasm serveApp;
}
