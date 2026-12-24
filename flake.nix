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
        runtimeLibraries = pkgs.lib.makeLibraryPath [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
        indy500 = pkgs.stdenv.mkDerivation {
          pname = "indianapolis500";
          version = "0.1.0";
          src = self;
          nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
          buildInputs = [ pkgs.SDL2 pkgs.zlib pkgs.openxr-loader ];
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
        packages.default = indy500;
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
