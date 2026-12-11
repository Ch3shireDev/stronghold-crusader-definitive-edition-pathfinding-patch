#!/bin/sh
# Installs the formation mod as a proxy CrusaderDE.dll.
# Usage: ./install.sh [path to "Stronghold Crusader Definitive Edition" folder]
set -e
GAME="${1:-$HOME/.steam/steam/steamapps/common/Stronghold Crusader Definitive Edition}"
PLUG="$GAME/Stronghold Crusader Definitive Edition_Data/Plugins/x86_64"
ORIG_SHA=fbcb93195fc7efca9bdac5204852efdd76f9818f59a6711750d77c9cef2831e2
HERE="$(cd "$(dirname "$0")" && pwd)"
PROXY="$HERE/build/CrusaderDE.dll"

[ -f "$PLUG/CrusaderDE.dll" ] || { echo "CrusaderDE.dll not found in: $PLUG"; exit 1; }
[ -f "$PROXY" ] || { echo "Build the mod first: $HERE/build.sh"; exit 1; }

cur=$(sha256sum "$PLUG/CrusaderDE.dll" | cut -d' ' -f1)
if [ "$cur" = "$ORIG_SHA" ]; then
    # fresh install, or Steam restored the original after an update/verify
    mv -f "$PLUG/CrusaderDE.dll" "$PLUG/CrusaderDE_orig.dll"
elif [ -f "$PLUG/CrusaderDE_orig.dll" ] && cmp -s "$PLUG/CrusaderDE.dll" "$PROXY"; then
    echo "Mod already installed."
    exit 0
elif [ -f "$PLUG/CrusaderDE_orig.dll" ]; then
    echo "Updating installed proxy."
else
    echo "CrusaderDE.dll is a different game build than this mod supports (sha256 $cur)."
    echo "Nothing changed."
    exit 1
fi
osha=$(sha256sum "$PLUG/CrusaderDE_orig.dll" | cut -d' ' -f1)
if [ "$osha" != "$ORIG_SHA" ]; then
    echo "CrusaderDE_orig.dll is not the supported build; the mod would stay inactive."
fi
cp "$PROXY" "$PLUG/CrusaderDE.dll"
echo "Installed. Settings: $PLUG/formation_mod.ini (created on first start), log: formation_mod.log"
