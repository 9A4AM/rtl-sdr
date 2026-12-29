#!/bin/sh
# Cross-compile and run the SIMD/DSP tests on ARM64 and ARMv7 under QEMU.
# Requires aarch64-linux-gnu-gcc, arm-linux-gnueabihf-gcc, qemu-aarch64 and
# qemu-arm (plus their cross libc/libm/pthread development files).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CC_A=${AARCH64_CC:-aarch64-linux-gnu-gcc}
CC_H=${ARMV7_CC:-arm-linux-gnueabihf-gcc}
QEMU_A=${QEMU_AARCH64:-qemu-aarch64}
QEMU_H=${QEMU_ARM:-qemu-arm}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/rtl-sdr-arm-qemu.XXXXXX")
trap 'rm -rf "$TMP"' EXIT

echo "== ARM64/ASIMD runtime tests =="
$CC_A -O2 -static -I"$ROOT/src" -I"$ROOT/tests" \
	"$ROOT/tests/test_simd.c" "$ROOT/src/rtl_simd.c" \
	"$ROOT/src/rtl_simd_neon.c" -lm -lpthread -o "$TMP/test_simd_a64"
$QEMU_A "$TMP/test_simd_a64"
RTL_SDR_SIMD=scalar $QEMU_A "$TMP/test_simd_a64"
$CC_A -O2 -static -I"$ROOT/src" -I"$ROOT/tests" \
	"$ROOT/tests/test_dsp.c" "$ROOT/src/rtl_dsp.c" \
	"$ROOT/src/rtl_simd.c" "$ROOT/src/rtl_simd_neon.c" \
	-lm -lpthread -o "$TMP/test_dsp_a64"
$QEMU_A "$TMP/test_dsp_a64"
$CC_A -O2 -static -I"$ROOT/src" -I"$ROOT/tests" \
	"$ROOT/tests/test_digital_dsp.c" "$ROOT/src/rtl_tcp_digital_dsp.c" \
	"$ROOT/src/rtl_tcp_digital_proto.c" "$ROOT/src/rtl_dsp.c" \
	"$ROOT/src/rtl_simd.c" "$ROOT/src/rtl_simd_neon.c" \
	-lm -lpthread -o "$TMP/test_digital_dsp_a64"
$QEMU_A "$TMP/test_digital_dsp_a64"
echo "ARM64/ASIMD runtime tests passed"

echo "== ARMv7 baseline + HWCAP_NEON runtime tests =="
ARMV7_FLAGS="-march=armv7-a -mfpu=vfpv3-d16 -mfloat-abi=hard"
$CC_H $ARMV7_FLAGS -DRTL_SIMD_HAVE_NEON_OBJECT=1 -I"$ROOT/src" \
	-I"$ROOT/tests" -c "$ROOT/tests/test_simd.c" -o "$TMP/test_simd_h.o"
$CC_H $ARMV7_FLAGS -DRTL_SIMD_HAVE_NEON_OBJECT=1 -I"$ROOT/src" \
	-c "$ROOT/src/rtl_simd.c" -o "$TMP/simd_h.o"
$CC_H -O2 -march=armv7-a -mfpu=neon -mfloat-abi=hard -I"$ROOT/src" \
	-c "$ROOT/src/rtl_simd_neon.c" -o "$TMP/neon_h.o"
$CC_H -static "$TMP/test_simd_h.o" "$TMP/simd_h.o" "$TMP/neon_h.o" \
	-lm -lpthread -o "$TMP/test_simd_h"
$QEMU_H -cpu cortex-a15 "$TMP/test_simd_h"
RTL_SDR_SIMD=scalar $QEMU_H -cpu cortex-a15 "$TMP/test_simd_h"
echo "ARMv7/NEON runtime tests passed"
