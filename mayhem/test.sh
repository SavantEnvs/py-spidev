#!/usr/bin/env bash
#
# mayhem/test.sh — run the spidev selftest built by mayhem/build.sh (upstream ships no tests).
# Known-answer checks against a loopback fake SPI device: property round-trips and validation,
# xfer/xfer2/xfer3 returning the transmitted bytes, readbytes from /dev/zero, writebytes argument
# errors. Each test prints "ok <name>"; a no-op binary prints nothing and fails here.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
cd "$SRC"

EXPECTED=10

emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

if [ ! -x "$SRC/spidev_selftest" ]; then
  echo "spidev_selftest missing — mayhem/build.sh did not build it" >&2
  emit_ctrf "spidev-selftest" 0 "$EXPECTED"
  exit 1
fi

out=$("$SRC/spidev_selftest" 2>&1)
rc=$?
printf '%s\n' "$out"
passed=$(grep -c '^ok ' <<<"$out" || true)
failed=$(( EXPECTED - passed ))
[ "$failed" -ge 0 ] || failed=0
if [ "$rc" -ne 0 ] && [ "$failed" -eq 0 ]; then failed=1; passed=$(( EXPECTED - 1 )); fi
emit_ctrf "spidev-selftest" "$passed" "$failed"
