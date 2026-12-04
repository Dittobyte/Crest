#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Fetch the same pinned sources as fetch_third_party.ps1. The Linux build does not use ISPC.
set -euo pipefail

tp="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/third_party"
mkdir -p -- "$tp"

if [[ ! -e "$tp/astc-encoder" ]]; then
    git clone --branch 5.7.1 https://github.com/ARM-software/astc-encoder.git "$tp/astc-encoder"
fi
if [[ ! -e "$tp/bc7enc_rdo" ]]; then
    git clone https://github.com/richgel999/bc7enc_rdo.git "$tp/bc7enc_rdo"
    git -C "$tp/bc7enc_rdo" checkout --detach b9438627eef73a1157e84201b6fa6eb2ffd6d9f0
fi

printf 'third_party ready in %s\n' "$tp"
