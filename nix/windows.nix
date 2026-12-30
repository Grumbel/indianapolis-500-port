# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

# 64-bit Windows, cross-compiled with MinGW, as in Kurvenrausch. SDL3 is
# nixpkgs' own, with desktop OpenGL turned back on. Anything else the exe
# imports (the MinGW thread library) is copied from the build's own outputs.
# zlib is linked in. opengl32.dll is a system library and is not copied.
#
#   nix build .#indy89-win64       the folder
#   nix build .#indy89-win64-zip   indy89-<version>-win64.zip
#   nix run .#indy89-win64         that folder under Wine, in a temporary prefix

{ pkgs
, version
, source
}:

let
  lib = pkgs.lib;
  crossPkgs = pkgs.pkgsCross.mingwW64;
  cc = crossPkgs.stdenv.cc;

  # nixpkgs turns OpenGL off for MinGW: openglSupport follows libGL, and
  # libGL is not a Windows library. SDL is then built with the EGL entry
  # points only, and a desktop context fails with "SDL not configured with
  # OpenGL/WGL support". The 3D view needs WGL. It loads opengl32.dll at
  # run time, so this does not link another library.
  sdl3 = crossPkgs.sdl3.overrideAttrs (old: {
    cmakeFlags = map (flag:
      if lib.hasPrefix "-DSDL_OPENGL" flag then lib.cmakeBool "SDL_OPENGL" true else flag
    ) old.cmakeFlags;
  });

  # nixpkgs' openxr-loader marks itself Linux/Darwin only, so build the same
  # source for MinGW directly.
  openxrLoader = crossPkgs.stdenv.mkDerivation {
    pname = "openxr-loader-win64";
    inherit (pkgs.openxr-loader) version src;
    nativeBuildInputs = [ pkgs.cmake pkgs.python3 ];
    # MinGW's winapifamily.h omits WINAPI_PARTITION_SYSTEM, which trips
    # OpenXR's -Werror=undef in src/common/xr_dependencies.h.
    env.NIX_CFLAGS_COMPILE = "-DWINAPI_PARTITION_SYSTEM=0";
    env.LDFLAGS = "-static-libgcc -static-libstdc++";
    postPatch = ''
      substituteInPlace src/loader/openxr.pc.in \
        --replace-fail '$'{exec_prefix}/@CMAKE_INSTALL_LIBDIR@ @CMAKE_INSTALL_FULL_LIBDIR@
    '';
    cmakeFlags = [
      "-DCMAKE_BUILD_TYPE=Release"
      "-DBUILD_TESTS=OFF"
      "-DBUILD_CONFORMANCE_TESTS=OFF"
      "-DBUILD_API_LAYERS=OFF"
      "-DDYNAMIC_LOADER=ON"
    ];
  };

  game = crossPkgs.stdenv.mkDerivation {
    pname = "indy89-win64-build";
    inherit version;
    src = source;
    nativeBuildInputs = [ pkgs.cmake ];
    buildInputs = [ sdl3 crossPkgs.zlib crossPkgs.windows.mcfgthreads openxrLoader ];
    cmakeFlags = [
      "-DCMAKE_BUILD_TYPE=Release"
      "-DPROJECT_VERSION_FULL=${version}"
      "-DBUILD_TESTING=OFF"
      "-DINDY89_OPENXR=ON"
      "-DOpenXR_DIR=${openxrLoader}/cmake"
      "-DSDL3_DIR=${sdl3.dev}/lib/cmake/SDL3"
    ];
  };

  # The folder to ship: the program, the DLLs it imports, the licence, a note.
  win64 = pkgs.runCommand "indy89-win64-${version}" { } ''
    mkdir -p $out
    cp ${game}/bin/indy89.exe $out/
    objdump=${cc}/bin/${cc.targetPrefix}objdump
    # SDL3.dll is in sdl3's "out" output; the default output is "lib".
    roots="${sdl3.out} ${sdl3.dev} ${crossPkgs.zlib} ${crossPkgs.windows.mcfgthreads} ${openxrLoader} ${cc.cc}"
    system_dll() {
      local n
      n=$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')
      case "$n" in
        kernel32.dll|user32.dll|gdi32.dll|advapi32.dll|shell32.dll|ole32.dll|oleaut32.dll|imm32.dll|winmm.dll|ws2_32.dll|version.dll|setupapi.dll|comctl32.dll|comdlg32.dll|shlwapi.dll|ucrtbase.dll|ntdll.dll|rpcrt4.dll|crypt32.dll|iphlpapi.dll|dwmapi.dll|opengl32.dll|glu32.dll|msvcrt.dll|userenv.dll|authz.dll|wldap32.dll|normaliz.dll|cfgmgr32.dll|bcrypt.dll|hid.dll|dinput8.dll|xinput1_4.dll|xinput1_3.dll|xinput9_1_0.dll|winhttp.dll|oleacc.dll|usp10.dll|uxtheme.dll|mpr.dll|netapi32.dll|psapi.dll|powrprof.dll|msimg32.dll|gdiplus.dll|d3d9.dll|d3d11.dll|dxgi.dll|dxva2.dll|dsound.dll|dinput.dll|winspool.drv|combase.dll|propsys.dll|shcore.dll|windows.storage.dll|kernelbase.dll|sechost.dll|bcryptprimitives.dll|cryptbase.dll|sspicli.dll|profapi.dll|nsi.dll|dnsapi.dll|mswsock.dll|wsock32.dll|avrt.dll|mmdevapi.dll|mfplat.dll|mf.dll|mfreadwrite.dll|gameinput.dll|api-ms-*|ext-ms-*)
          return 0 ;;
      esac
      return 1
    }
    find_dll() {
      local name="$1" root hit
      for root in $roots; do
        [ -d "$root" ] || continue
        hit=$(find "$root" -iname "$name" -type f -print -quit)
        if [ -n "$hit" ]; then printf '%s\n' "$hit"; return 0; fi
      done
      return 1
    }
    seen=" "
    copy_imports() {
      local file="$1" dll path
      while read -r dll; do
        [ -n "$dll" ] || continue
        case "$seen" in *" $dll "*) continue ;; esac
        seen="$seen$dll "
        system_dll "$dll" && continue
        path=$(find_dll "$dll") || {
          echo "indy89: the Windows build imports $dll, which is not in the MinGW outputs" >&2
          exit 1
        }
        cp "$path" "$out/$(basename "$path")"
        copy_imports "$path"
      done < <("$objdump" -p "$file" | awk '/DLL Name/{print $3}')
    }
    copy_imports $out/indy89.exe
    cp ${source}/LICENSES/GPL-3.0-or-later.txt $out/COPYING.txt
    cat > $out/README.txt <<EOF
    Indianapolis 500: Spec-89 ${version}
    A port of the 1990 Amiga game. The original disk is not included.

    Put an ADF image, or a ZIP file with one inside, in this folder and
    start indy89.exe. A command prompt can pass that file instead, and
    dragging it onto indy89.exe does the same. Arrow keys or a gamepad
    drive. F12 opens the port menu, F11 switches to fullscreen.

    Changes to the disk and savestates are kept in
    %APPDATA%\\indy89\\state, settings in %APPDATA%\\indy89\\config. To keep
    everything here instead, create a folder named userdata next to
    indy89.exe, and take it along to a new version.

    Licence: GPL-3.0-or-later (COPYING.txt).
    Source: https://github.com/Grumbel/indianapolis-500-port
    EOF
    sed -i 's/^    //; s/$/\r/' $out/README.txt
  '';

  win64Zip = pkgs.runCommand "indy89-${version}-win64.zip" { nativeBuildInputs = [ pkgs.zip ]; } ''
    mkdir -p $out
    work=$(mktemp -d)
    cp -r --no-preserve=mode ${win64} "$work/indy89-${version}-win64"
    cd "$work"
    zip -r -9 $out/indy89-${version}-win64.zip indy89-${version}-win64
  '';

  # Run the folder under Wine without touching ~/.wine. The caller's
  # directory stays current, so a disk left there is found. A path that
  # exists is turned into a Windows path; Wine does not do that itself.
  win64App = {
    type = "app";
    program = lib.getExe (pkgs.writeShellApplication {
      name = "indy89-win64";
      runtimeInputs = [ pkgs.wineWow64Packages.stable pkgs.coreutils ];
      text = ''
        saved_debug="''${WINEDEBUG-}"
        unset WINEPREFIX WINEARCH WINEDLLOVERRIDES WINEDEBUG WINELOADER WINESERVER WINEDLLPATH
        WINEPREFIX="$(mktemp -d)"
        export WINEPREFIX
        export WINEARCH=win64
        export WINEDLLOVERRIDES="mscoree,mshtml="
        # Device setup prints a screen of fixme lines. Keep the caller's
        # WINEDEBUG when they set one.
        if [ -n "$saved_debug" ]; then export WINEDEBUG="$saved_debug"; else export WINEDEBUG=-all; fi
        cleanup() {
          wineserver -k >/dev/null 2>&1 || true
          wineserver -w >/dev/null 2>&1 || true
          rm -rf "$WINEPREFIX"
        }
        trap cleanup EXIT
        wineboot --init >/dev/null 2>&1 || true
        wineserver -w >/dev/null 2>&1 || true
        args=()
        for a in "$@"; do
          if [ -e "$a" ]; then
            winpath="$(winepath -w "$a")"
            args+=("$winpath")
          else
            args+=("$a")
          fi
        done
        wine ${win64}/indy89.exe "''${args[@]}"
      '';
    });
    meta.description = "Run the Windows build of Indianapolis 500: Spec-89 under Wine";
  };

in {
  inherit win64 win64Zip win64App;
}
