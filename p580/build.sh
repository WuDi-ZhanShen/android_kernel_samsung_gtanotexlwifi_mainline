#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$ROOT/out/p580}
JOBS=${JOBS:-8}
export ARCH=arm64 LLVM=1
make -C "$ROOT" O="$OUT" p580_mainline_defconfig
if [[ ${P580_DEBUG:-0} == 1 ]]; then
    "$ROOT/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" "$ROOT/p580/configs/debug.fragment"
fi
make -C "$ROOT" O="$OUT" olddefconfig
make -C "$ROOT" O="$OUT" -j"$JOBS" Image dtbs modules
make -C "$ROOT" O="$OUT" M="$ROOT/p580/modules" MO="$OUT/p580-modules" -j"$JOBS" modules
make -C "$ROOT" O="$OUT" INSTALL_MOD_PATH="$OUT/modules-stage" modules_install
make -C "$ROOT" O="$OUT" M="$ROOT/p580/modules" MO="$OUT/p580-modules" INSTALL_MOD_PATH="$OUT/modules-stage" modules_install
printf 'Kernel output %s\n' "$OUT"
