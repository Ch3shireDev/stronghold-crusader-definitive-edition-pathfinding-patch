#!/bin/sh
# Restores the original CrusaderDE.dll.
set -e
GAME="${1:-$HOME/.steam/steam/steamapps/common/Stronghold Crusader Definitive Edition}"
PLUG="$GAME/Stronghold Crusader Definitive Edition_Data/Plugins/x86_64"
if [ -f "$PLUG/CrusaderDE_orig.dll" ]; then
    mv -f "$PLUG/CrusaderDE_orig.dll" "$PLUG/CrusaderDE.dll"
    echo "Original CrusaderDE.dll restored."
else
    echo "Mod is not installed (no CrusaderDE_orig.dll)."
fi
