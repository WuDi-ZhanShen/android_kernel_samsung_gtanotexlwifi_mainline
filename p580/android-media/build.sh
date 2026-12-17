#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build optional SM-P580 Android media modules out of tree. Do not edit the kernel checkout.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
OUT=$(realpath "${OUT:-$ROOT/out/p580}")
JOBS=${JOBS:-8}
T=$OUT/p580-android-media
release=$(cat "$OUT/include/config/kernel.release")
test -s "$OUT/Module.symvers"
mkdir -p "$T"/{mfc,vcm}
base=$ROOT/drivers/media/platform/samsung/s5p-mfc
cp "$base"/*.[ch] "$base/Makefile" "$T/mfc/"
cp "$ROOT/drivers/media/i2c/dw9807-vcm.c" "$T/vcm/"
printf 'obj-m := dw9807-vcm.o\n' > "$T/vcm/Makefile"
for sub in mfc vcm; do
    patch --batch --forward --fuzz=0 -d "$T/$sub" -p1 < "$HERE/$sub.patch"
    make -C "$ROOT" O="$OUT" M="$T/$sub" ARCH=arm64 LLVM=1 -j"$JOBS" modules
done
for module in "$T/mfc/s5p-mfc.ko" "$T/vcm/dw9807-vcm.ko"; do
    llvm-strip --strip-debug "$module"
    test "$(modinfo -F vermagic "$module" | cut -d' ' -f1)" = "$release"
    sha256sum "$module"
done
