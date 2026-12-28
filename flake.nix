# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
{
  description = "Indianapolis 500: The Simulation - port of the Amiga game to Linux";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    flake-utils.url = "github:numtide/flake-utils";
  };

  outputs = { self, nixpkgs, flake-utils }:
    flake-utils.lib.eachSystem [ "x86_64-linux" "aarch64-linux" ] (system:
      let
        pkgs = nixpkgs.legacyPackages.${system};
        # VERSION is the only place the version is written. A -dev version
        # gains .<revCount>+g<shortRev> (revCount or 0 when the clone is shallow).
        versionBase = nixpkgs.lib.fileContents ./VERSION;
        gitRev = self.shortRev or self.dirtyShortRev or "dirty";
        version =
          if nixpkgs.lib.hasInfix "-dev" versionBase
          then "${versionBase}.${toString (self.revCount or 0)}+g${gitRev}"
          else versionBase;
        runtimeLibraries = pkgs.lib.makeLibraryPath [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
        zlibSrc = pkgs.srcOnly pkgs.zlib;
        win = import ./nix/windows.nix { inherit pkgs version; source = self; };
        wasm = import ./nix/wasm.nix {
          inherit pkgs version zlibSrc;
          source = self;
          sdlSrc = pkgs.sdl3.src;
          sdlVersion = pkgs.sdl3.version;
        };
        r36s = import ./nix/r36s.nix { inherit pkgs version; source = self; };
        site = import ./nix/site.nix {
          inherit pkgs self version;
          packages = {
            indy500-win64-zip = win.win64Zip;
            indy500-r36s-portmaster-zip = r36s.portmasterZip;
            indy500-wasm = wasm.indy500Wasm;
          };
        };
        indy500 = pkgs.stdenv.mkDerivation {
          pname = "indianapolis500";
          inherit version;
          src = self;
          nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
          buildInputs = [ pkgs.sdl3 pkgs.zlib pkgs.openxr-loader ];
          cmakeFlags = [ "-DPROJECT_VERSION_FULL=${version}" ];
          doCheck = true;
          # SteamVR's runtime looks for these by name (src/gl/vr.cpp).
          postFixup = "patchelf --add-rpath ${runtimeLibraries} $out/bin/indy500";
          meta = {
            mainProgram = "indy500";
            description = "Port of the Amiga game Indianapolis 500: The Simulation";
            license = pkgs.lib.licenses.gpl3Plus;
            platforms = pkgs.lib.platforms.linux;
          };
        };
      in {
        packages = {
          default = indy500;
          inherit indy500;
          indy500-win64 = win.win64;
          indy500-win64-zip = win.win64Zip;
          sdl3-wasm = wasm.sdl3Wasm;
          indy500-wasm = wasm.indy500Wasm;
          arkos-sysroot = r36s.sysroot;
          sdl3-r36s = r36s.sdl3;
          indy500-r36s = r36s.r36s;
          indy500-r36s-portmaster = r36s.portmaster;
          indy500-r36s-portmaster-zip = r36s.portmasterZip;
          site = site.packages.site;
          site-builds = site.packages.site-builds;
          release-win64 = site.packages.release-win64;
          release-r36s = site.packages.release-r36s;
          release-wasm = site.packages.release-wasm;
        };
        apps = site.apps // {
          indy500-wasm = wasm.serveApp;
        };
        checks.build = indy500;
        devShells.default = pkgs.mkShell {
          inputsFrom = [ indy500 ];
          shellHook = ''
            export LD_LIBRARY_PATH=${runtimeLibraries}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
          '';
          packages = [ (pkgs.python3.withPackages (p: [ p.capstone ])) ];
        };
      });
}
