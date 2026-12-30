# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
{
  description = "Indianapolis 500: Spec-89 - port of the Amiga game to Linux";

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
            indy89-win64-zip = win.win64Zip;
            indy89-r36s-portmaster-zip = r36s.portmasterZip;
            indy89-wasm = wasm.indy89Wasm;
          };
        };
        launcher = import ./nix/launcher.nix { inherit pkgs; game = "indy89"; };
        indy89 = pkgs.stdenv.mkDerivation {
          pname = "indy89";
          inherit version;
          src = self;
          nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
          buildInputs = [ pkgs.sdl3 pkgs.zlib pkgs.openxr-loader pkgs.openvr ];
          cmakeFlags = [ "-DPROJECT_VERSION_FULL=${version}" ];
          doCheck = true;
          postInstall = launcher.install;
          # SteamVR's runtime looks for these by name (src/gl/vr.cpp).
          postFixup = "patchelf --add-rpath ${runtimeLibraries} $out/bin/indy89";
          meta = {
            mainProgram = "indy89";
            description = "Indianapolis 500: Spec-89, a port of the Amiga game";
            license = pkgs.lib.licenses.gpl3Plus;
            platforms = pkgs.lib.platforms.linux;
          };
        };
        packages = {
          default = indy89;
          inherit indy89;
          indy89-win64 = win.win64;
          indy89-win64-zip = win.win64Zip;
          sdl3-wasm = wasm.sdl3Wasm;
          indy89-wasm = wasm.indy89Wasm;
          arkos-sysroot = r36s.sysroot;
          sdl3-r36s = r36s.sdl3;
          indy89-r36s = r36s.r36s;
          indy89-r36s-portmaster = r36s.portmaster;
          indy89-r36s-portmaster-zip = r36s.portmasterZip;
          site = site.packages.site;
          site-builds = site.packages.site-builds;
          release-win64 = site.packages.release-win64;
          release-r36s = site.packages.release-r36s;
          release-wasm = site.packages.release-wasm;
        };
        dev = import ./nix/dev-commands.nix {
          inherit pkgs;
          game = "indy89";
          libraries = [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
        };
        indy89Packages = pkgs.lib.filterAttrs (name: _: pkgs.lib.hasPrefix "indy89" name) packages;
      in {
        inherit packages;
        apps = site.apps // {
          indy89-wasm = wasm.serveApp;
          indy89-win64 = win.win64App;
        };
        # `nix flake check` builds every package named indy89*. A new one
        # is included without a hand-written list.
        checks = indy89Packages // import ./nix/checks.nix {
          inherit pkgs self version;
          programs = { indy89 = indy89; };
        };
        devShells.default = pkgs.mkShell {
          inputsFrom = [ indy89 ];
          inherit (dev) shellHook;
          packages = dev.packages ++ [ (pkgs.python3.withPackages (p: [ p.capstone ])) ];
        };
      });
}
