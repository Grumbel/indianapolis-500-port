<!-- SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Indianapolis 500 for the R36S (ArkOS) and other PortMaster handhelds

Port of the 1990 Amiga game. The original code runs on an emulated Amiga; the
3D view is drawn with OpenGL ES 3.0. Native aarch64, linked against an
ArkOS-era (Ubuntu 19.10) userland. SDL2 comes in `libs/` because the copy on
ArkOS is too old for this build. The picture fills the 640x480 screen.

The game disk is not included. Put an ADF image, or the ZIP it came in, into
the `indy500/` folder next to the program.

## Install

Copy `Indy500.sh` and the `indy500/` folder to `/roms/ports/`, or put the zip
into `ports/PortMaster/autoinstall/` and start PortMaster once. Then copy the
disk into `/roms/ports/indy500/`.

## Controls

| Button | Action |
|---|---|
| Left stick | steering; in menus, the joystick |
| Left / right trigger | throttle / brake |
| A, B | full throttle, brake; select in menus |
| D-pad up / down | previous / next screen; joystick in menus |
| D-pad left / right | lower / raise the value shown |
| Shoulders | previous / next item on the screen |
| X | hold the speed; in menus, Space |
| Y | confirm in the pit box |
| Back | the game's menu |
| Start | the port's menu (savestates, graphics) |
| Right stick | look around |
| Select+Start | quit |

Saves and the copied disk stay in `indy500/conf/`.

Source and licence (GPL-3.0-or-later): https://github.com/Grumbel/indianapolis-500-port
