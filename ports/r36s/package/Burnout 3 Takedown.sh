#!/bin/bash
# PORTMASTER: burnout3takedown.zip, Burnout 3 Takedown.sh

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

source $controlfolder/control.txt
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
get_controls

GAMEDIR=/$directory/ports/burnout3takedown

cd $GAMEDIR
> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

# Video driver, for the install screen as well as the game.
[ "$CFW_NAME" = "knulli" ] || export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}"      # Knulli picks its own video driver (its SDL has no kmsdrm)
echo "VIDEO: cfw=$CFW_NAME driver=${SDL_VIDEODRIVER:-auto} wayland=${WAYLAND_DISPLAY:-none} xdg=${XDG_RUNTIME_DIR:-none} display=${DISPLAY:-none} dri=$(ls /dev/dri 2>/dev/null | tr '\n' ' ')"
[ "$CFW_NAME" = "knulli" ] || for mali in /usr/lib/aarch64-linux-gnu/libmali-bifrost-g31*gbm*.so* /usr/lib/libmali-bifrost-g31*gbm*.so*; do
  [ -r "$mali" ] && { export SDL_VIDEO_EGL_DRIVER="$mali" SDL_VIDEO_GL_DRIVER="$mali"; break; }
done

# First run: install the game's files from the player's disc image.
if [ ! -f "$GAMEDIR/gamedata/default.xbe" ]; then
  installer="$GAMEDIR/tools/xiso_install.${DEVICE_ARCH}"
  $ESUDO chmod +x "$installer" "$GAMEDIR/tools/patchscript"
  B3_ISO=""
  why="Copy your PAL Xbox disc image (.iso) into ports/burnout3takedown and start the port again."
  while IFS= read -r iso; do
    if out=$("$installer" --check "$iso"); then B3_ISO="$iso"; break; fi
    why="$(basename "$iso"): $(echo "$out" | tail -n 1)"
  done < <(find "$GAMEDIR" "$GAMEDIR/gamedata" "/$directory/xbox" -maxdepth 1 -type f -iname '*.iso' 2>/dev/null)
  if [ -z "$B3_ISO" ]; then
    pm_message "$why"
    sleep 10
    pm_finish
    exit 1
  fi
  export GAMEDIR B3_ISO DEVICE_ARCH
  export PATCHER_FILE="$GAMEDIR/tools/patchscript"
  export PATCHER_GAME="Burnout 3: Takedown"
  export PATCHER_TIME="about 5 minutes"
  rm -f "$GAMEDIR/install.txt"
  opened=$SECONDS
  if [ -f "$controlfolder/utils/patcher.txt" ]; then
    source "$controlfolder/utils/patcher.txt"
  fi
  if [ ! -f "$GAMEDIR/install.txt" ] && [ $((SECONDS - opened)) -lt 10 ]; then      # no patcher, or its screen could not open: install without it
    pm_message "Installing the game from your disc image, $PATCHER_TIME. Keep the device on."
    "$PATCHER_FILE"
  fi
  [ -f "$GAMEDIR/gamedata/default.xbe" ] || { pm_finish; exit 1; }
fi

export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
export B3_CFW="$CFW_NAME"      # muOS: A/B and X/Y start swapped (Settings > Controllers > SWAP A/B X/Y)
chmod +x "$GAMEDIR/burnout3.${DEVICE_ARCH}"

$GPTOKEYB "burnout3.${DEVICE_ARCH}" &
pm_platform_helper "$GAMEDIR/burnout3.${DEVICE_ARCH}"
cd "$GAMEDIR/gamedata"
"$GAMEDIR/burnout3.${DEVICE_ARCH}"

pm_finish
