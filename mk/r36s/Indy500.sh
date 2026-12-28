#!/bin/bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Indianapolis 500: PortMaster launcher for the R36S / ArkOS (and alike).

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}
if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi
source "$controlfolder/control.txt"
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
get_controls

GAMEDIR="/$directory/ports/indy500"
cd "$GAMEDIR" || exit 1
> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

# The game disk is not part of the port. An ADF or a ZIP with one inside.
shopt -s nullglob
disk=""
for f in "$GAMEDIR"/*.adf "$GAMEDIR"/*.ADF "$GAMEDIR"/*.zip "$GAMEDIR"/*.ZIP; do
  disk="$f"
  break
done
if [ -z "$disk" ]; then
  echo "Put the game disk (an ADF, or a ZIP with one inside) into $GAMEDIR and start again."
  exit 1
fi

mkdir -p "$GAMEDIR/conf"
export XDG_CONFIG_HOME="$GAMEDIR/conf"
export XDG_DATA_HOME="$GAMEDIR/conf"
export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}"
export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa}"

# Select+Start quits. SDL3 is the one shipped in libs/ (ArkOS does not have it).
$GPTOKEYB "indy500" &
pm_platform_helper "$GAMEDIR/indy500"
export LD_LIBRARY_PATH="$GAMEDIR/libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
./indy500 --fullscreen --msaa 4 --save-dir "$GAMEDIR/conf" "$disk"
pm_finish
