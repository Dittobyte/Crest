#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the native developer executable from the already lifted ELF archives.
# Usage: bash game-build/scripts/build_fefw.sh [extra CMake options]
# FEFW_LIB_DIR selects the archive folder; NX_BUILD selects the build folder.
# NX_JOBS sets the compile jobs (default: ninja's), and NX_RT_FLAGS sets extra runtime compiler flags.
set -euo pipefail

root=$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
src=$root/game-build/fefw
: "${FEFW_LIB_DIR:=$root/work/build/fefw}" "${NX_BUILD:=$src/build/linux}"
jobs=()
[[ -n ${NX_JOBS:-} ]] && jobs=(-j "$NX_JOBS")

lto=OFF
if [[ ${NX_EXTRA_FLAGS:-} == *-flto* ]]; then
    lto=ON
fi

cmake -S "$src" -B "$NX_BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DNXRT_LINUX_NATIVE=ON -DNXRT_BUILD_GFX=ON -DNXRT_BUILD_GAMES=ON \
    "-DFEFW_LIB_DIR=$FEFW_LIB_DIR" "-DFEFW_RT_FLAGS=${NX_RT_FLAGS:-}" \
    "-DFEFW_THINLTO=$lto" "-DFEFW_LTO_JOBS=${NX_LTO_JOBS:-${NX_JOBS:-}}" "$@"
exec ninja -C "$NX_BUILD" "${jobs[@]}" fefw
