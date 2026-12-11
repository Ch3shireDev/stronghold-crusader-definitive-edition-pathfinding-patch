#!/bin/sh
# Builds the proxy CrusaderDE.dll with mingw-w64.
set -e
cd "$(dirname "$0")"
mkdir -p build
x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -std=gnu11 -shared -static-libgcc \
    -o build/CrusaderDE.dll src/proxy.c src/pathing.c src/mp.c src/thunks.S src/exports.def \
    -Wl,--enable-stdcall-fixup -s
echo "built build/CrusaderDE.dll"
