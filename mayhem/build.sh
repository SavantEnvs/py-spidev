#!/usr/bin/env bash
#
# mayhem/build.sh — build the spidev fuzz harness, its standalone reproducer, and the selftest.
#
# py-spidev is one CPython extension source (spidev_module.c). Upstream builds it with setuptools as
# a shared module; here it is compiled straight into binaries that embed CPython (python3-dev from
# apt, located with python3-config), with ioctl/open wrapped to a loopback fake device (fake_spi.c).
# Re-runnable and offline: no fetches, outputs are overwritten in place.
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${STANDALONE_FUZZ_MAIN:=/opt/mayhem/StandaloneFuzzTargetMain.c}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS CC LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

PY_INC=$(python3-config --includes)
PY_LIBS=$(python3-config --embed --ldflags)
WRAP="-Wl,--wrap=ioctl -Wl,--wrap=open -Wl,--wrap=open64"
H="$SRC/mayhem/fuzz_spidev/fuzz_spidev.c"
COMMON=("$SRC/spidev_module.c" "$SRC/mayhem/fake_spi.c" -I"$SRC/mayhem")

# 1+2) The fuzz harness and its run-once reproducer. The project source (spidev_module.c) is compiled
#      in the same command with $SANITIZER_FLAGS + $DEBUG_FLAGS, so the fuzzed code is instrumented.
# shellcheck disable=SC2086
$CC $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE $PY_INC \
    "$H" "${COMMON[@]}" "$SRC/mayhem/lsan_off.c" $WRAP $PY_LIBS -o "$SRC/fuzz_spidev"
# shellcheck disable=SC2086
$CC $SANITIZER_FLAGS $DEBUG_FLAGS $PY_INC \
    "$STANDALONE_FUZZ_MAIN" "$H" "${COMMON[@]}" "$SRC/mayhem/lsan_off.c" $WRAP $PY_LIBS \
    -o "$SRC/fuzz_spidev-standalone"

# 3) The functional selftest, with normal flags (no sanitizers).
# shellcheck disable=SC2086
$CC -O2 $COVERAGE_FLAGS $PY_INC "$SRC/mayhem/spidev_selftest.c" "${COMMON[@]}" $WRAP $PY_LIBS \
    -o "$SRC/spidev_selftest"
