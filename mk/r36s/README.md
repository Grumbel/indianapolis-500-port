<!-- SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Indianapolis 500: Spec-89 for the R36S (ArkOS) and other PortMaster handhelds

Port of the 1990 Amiga game. The original code runs on an emulated Amiga; the
3D view is drawn with OpenGL ES 3.0. Native aarch64, linked against an
ArkOS-era (Ubuntu 19.10) userland. SDL3 comes in `libs/` because ArkOS does
not ship it. The picture fills the 640x480 screen.

The game disk is not included. Put an ADF image, or the ZIP it came in, into
the `indy89/` folder next to the program.

## Install

Copy `Indy89.sh` and the `indy89/` folder to `/roms/ports/`, or put the zip
into `ports/PortMaster/autoinstall/` and start PortMaster once. Then copy the
disk into `/roms/ports/indy89/`.

## Controls

| Button | Action |
|---|---|
| Left stick | steering; in menus, the joystick |
| Right / left trigger | throttle / brake |
| A, B | full throttle, brake; select in menus |
| D-pad up / down | previous / next screen; joystick in menus |
| D-pad left / right | lower / raise the value shown |
| Right / left shoulder | full throttle / full brake while driving |
| X | hold the speed; in menus, Space |
| Y | confirm in the pit box |
| Back | the game's menu |
| Start | the port's menu (savestates, graphics) |
| Right stick | look around |
| Select+Start | quit |

Saves and the copied disk stay in `indy89/conf/`.

Source and licence (GPL-3.0-or-later): https://github.com/Grumbel/indianapolis-500-port
