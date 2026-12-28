# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

# 64-bit Windows, cross-compiled with MinGW, as in Kurvenrausch. nixpkgs'
# SDL2 is the compatibility layer over SDL3, which the program loads at run
# time, so both DLLs are shipped. Anything else the exe imports (zlib, the
# MinGW thread library) is copied from the build's own outputs.
#
#   nix build .#indy500-win64       the folder
#   nix build .#indy500-win64-zip   indy500-<version>-win64.zip

{ pkgs
, version
, source
}:

let
  lib = pkgs.lib;
  crossPkgs = pkgs.pkgsCross.mingwW64;
  cc = crossPkgs.stdenv.cc;

  game = crossPkgs.stdenv.mkDerivation {
    pname = "indy500-win64-build";
    inherit version;
    src = source;
    nativeBuildInputs = [ pkgs.cmake ];
    buildInputs = [ crossPkgs.SDL2 crossPkgs.zlib crossPkgs.windows.mcfgthreads ];
    cmakeFlags = [
      "-DCMAKE_BUILD_TYPE=Release"
      "-DBUILD_TESTING=OFF"
      "-DINDY500_OPENXR=OFF"
      "-DSDL2_DIR=${crossPkgs.SDL2.dev}/lib/cmake/SDL2"
    ];
  };

  # The folder to ship: the program, the DLLs it imports, the licence, a note.
  win64 = pkgs.runCommand "indy500-win64-${version}" { } ''
    mkdir -p $out
    cp ${game}/bin/indy500.exe $out/
    objdump=${cc}/bin/${cc.targetPrefix}objdump
    # SDL2.dll is in the dev output; SDL3.dll is in sdl3's own output.
    roots="${crossPkgs.SDL2} ${crossPkgs.SDL2.dev} ${crossPkgs.sdl3} ${crossPkgs.sdl3.dev} ${crossPkgs.zlib} ${crossPkgs.windows.mcfgthreads} ${cc.cc}"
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
          echo "indy500: the Windows build imports $dll, which is not in the MinGW outputs" >&2
          exit 1
        }
        cp "$path" "$out/$(basename "$path")"
        copy_imports "$path"
      done < <("$objdump" -p "$file" | awk '/DLL Name/{print $3}')
    }
    copy_imports $out/indy500.exe
    # sdl2-compat loads SDL3.dll by name. It is not in the import table.
    # The DLL is in sdl3's "out" output; the default output is "lib".
    cp ${crossPkgs.sdl3.out}/bin/SDL3.dll $out/
    copy_imports $out/SDL3.dll
    cp ${source}/LICENSES/GPL-3.0-or-later.txt $out/COPYING.txt
    cat > $out/README.txt <<EOF
    Indianapolis 500: The Simulation ${version}
    A port of the 1990 Amiga game. The original disk is not included.

    From a command prompt, in this folder:

      indy500.exe game.zip

    game.zip is the original disk as an ADF image, or a ZIP file with one
    inside. Dragging the file onto indy500.exe does the same. Arrow keys or
    a gamepad drive. F12 opens the port menu, F11 switches to fullscreen.

    Changes to the disk and savestates are kept in
    %LOCALAPPDATA%\\indianapolis500. Settings are kept in
    %APPDATA%\\indianapolis500.

    Licence: GPL-3.0-or-later (COPYING.txt).
    Source: https://github.com/Grumbel/indianapolis-500-port
    EOF
    sed -i 's/^    //; s/$/\r/' $out/README.txt
  '';

  win64Zip = pkgs.runCommand "indy500-${version}-win64.zip" { nativeBuildInputs = [ pkgs.zip ]; } ''
    mkdir -p $out
    work=$(mktemp -d)
    cp -r --no-preserve=mode ${win64} "$work/indy500-${version}-win64"
    cd "$work"
    zip -r -9 $out/indy500-${version}-win64.zip indy500-${version}-win64
  '';

in {
  inherit win64 win64Zip;
}
