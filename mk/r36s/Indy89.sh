#!/bin/bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Indianapolis 500: Spec-89, PortMaster launcher for the R36S / ArkOS.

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

GAMEDIR="/$directory/ports/indy89"
cd "$GAMEDIR" || exit 1
> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

# The game disk is not part of the port. With no file on the command line,
# indy89 uses an ADF image or a ZIP file in this folder, and shows where to
# put one when the folder has neither.

mkdir -p "$GAMEDIR/conf"
export XDG_CONFIG_HOME="$GAMEDIR/conf"
export XDG_DATA_HOME="$GAMEDIR/conf"
export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}"
export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa}"
# SDL3 KMS/DRM on ArkOS/dArkOS: libEGL.so.1 is not the Mali driver. Point at
# the bifrost stack so the OpenGL context can load EGL/GLES.
if [ -z "${SDL_EGL_LIBRARY:-}" ] && [ -e /usr/lib/aarch64-linux-gnu/libMali.so ]; then
  export SDL_EGL_LIBRARY=/usr/lib/aarch64-linux-gnu/libMali.so
  export SDL_VIDEO_EGL_DRIVER="${SDL_VIDEO_EGL_DRIVER:-$SDL_EGL_LIBRARY}"
  export SDL_VIDEO_GL_DRIVER="${SDL_VIDEO_GL_DRIVER:-$SDL_EGL_LIBRARY}"
fi

# Select+Start quits. SDL3 is the one shipped in libs/ (ArkOS does not have it).
$GPTOKEYB "indy89" &
pm_platform_helper "$GAMEDIR/indy89"
export LD_LIBRARY_PATH="$GAMEDIR/libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# A picture for each refresh of the display needs the full clocks: the governors
# that save power lower them between the pictures. Put back afterwards.
governors=()
for g in /sys/devices/system/cpu/cpufreq/policy0/scaling_governor \
         /sys/devices/platform/*.gpu/devfreq/*.gpu/governor \
         /sys/devices/platform/dmc/devfreq/dmc/governor; do
  [ -e "$g" ] && governors+=("$g" "$(cat "$g")")
done
set_governor() { echo "$2" | ${ESUDO:-} tee "$1" > /dev/null 2>&1; }
restore_governors() {
  for ((i = 0; i < ${#governors[@]}; i += 2)); do set_governor "${governors[i]}" "${governors[i + 1]}"; done
}
trap restore_governors EXIT
for ((i = 0; i < ${#governors[@]}; i += 2)); do set_governor "${governors[i]}" performance; done

./indy89 --fullscreen --msaa 4 --save-dir "$GAMEDIR/conf"
restore_governors
pm_finish
