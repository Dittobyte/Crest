#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Configure and build a game's module archives with native Linux Clang and Ninja.
# Usage: bash recomp/scripts/build_game.sh <id> [extra Ninja args, e.g. -k 0]
# NX_JOBS (default 4), NX_BUILD (default <root>/work/build/<id>), NX_EXTRA_FLAGS (docs/PGO.md).
# NX_PYTHON can select an existing Python with the lifter's packages; otherwise use CMake's default.
# sccache is used if available unless NX_NO_SCCACHE is set.
# A dump must already be prepared (FEFW: tools/nso/prepare_exefs.py).
set -euo pipefail

if [[ -z "${1:-}" ]]; then
    printf 'usage: %s <id> [Ninja args]\n' "$0" >&2
    exit 2
fi
game=$1
shift
recomp=$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname -- "$recomp")
if [[ ! -f "$recomp/games/$game/CMakeLists.txt" ]]; then
    printf 'no game folder games/%s\n' "$game" >&2
    exit 2
fi

: "${NX_BUILD:=$root/work/build/$game}" "${NX_JOBS:=4}"
export SCCACHE_DIR="${SCCACHE_DIR:-$root/work/build/sccache}"
export SCCACHE_SERVER_PORT="${SCCACHE_SERVER_PORT:-24339}"
export SCCACHE_CACHE_SIZE="${SCCACHE_CACHE_SIZE:-20G}"
python_args=()
if [[ -n "${NX_PYTHON:-}" ]]; then
    python_args+=("-DNX_PYTHON=$NX_PYTHON")
fi

cmake -S "$recomp/games/$game" -B "$NX_BUILD" -G Ninja \
    "-DCMAKE_TOOLCHAIN_FILE=$recomp/cmake/clang-linux.cmake" -DCMAKE_BUILD_TYPE=Release \
    "-DNX_ROOT=$root" "-DNX_EXTRA_FLAGS=${NX_EXTRA_FLAGS:-}" "${python_args[@]}"
exec cmake --build "$NX_BUILD" --target "${game}_modules" -- -j "$NX_JOBS" "$@"
