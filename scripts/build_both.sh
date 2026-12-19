#!/usr/bin/env bash
set -e
export VITASDK=/usr/local/vitasdk
export PATH="$VITASDK/bin:$PATH"
OUT="/mnt/c/Users/pokim/Downloads/supercow_vita_out"
mkdir -p "$OUT"

cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -DSF_RELEASE=ON
cmake --build build -j4
cp build/Supercow.vpk "$OUT/Supercow.vpk"

cmake -S . -B build-debug -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -DSF_RELEASE=OFF
cmake --build build-debug -j4
cp build-debug/Supercow.vpk "$OUT/Supercow_debug.vpk"

ls -lh "$OUT/Supercow.vpk" "$OUT/Supercow_debug.vpk"
