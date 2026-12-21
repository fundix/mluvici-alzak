#!/usr/bin/env bash
# Builds the Alzak unit test app and runs it on an emulated ESP32 (QEMU).
# Exit code 0 only if every Unity test passed.
#
# Usage: scripts/qemu_unit_tests.sh
#   ALZAK_TEST_TIMEOUT  seconds to wait for the tests (default 600)
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
app="$root/alzak-fw/tests/unit_test_app"
timeout_s="${ALZAK_TEST_TIMEOUT:-600}"

# The activation script reads unset variables, so relax -u while sourcing it.
set +u
# shellcheck disable=SC1090
source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" >/dev/null
set -u
cd "$app"

build_log="$app/build/test_build.log"
mkdir -p "$app/build"
# reconfigure picks up new test_*.c and fixture files (the test app globs them)
if ! { idf.py reconfigure && idf.py build; } >"$build_log" 2>&1; then
  grep -E "error|Error" "$build_log" | head -30 || true
  echo "BUILD FAILED, full log: $build_log" >&2
  exit 2
fi

log="$app/build/qemu_test.log"
idf.py qemu </dev/null >"$log" 2>&1 &
idf_pid=$!

finished=0
for ((i = 0; i < timeout_s; i++)); do
  if grep -q "ALZAK_TESTS_DONE" "$log" 2>/dev/null; then
    finished=1
    break
  fi
  if ! kill -0 "$idf_pid" 2>/dev/null; then
    break
  fi
  sleep 1
done

# Stop only the QEMU instance started for this app.
qemu_pids="$(pgrep -f "qemu-system-xtensa.*$app/build" || true)"
[[ -n "$qemu_pids" ]] && kill $qemu_pids 2>/dev/null || true
kill "$idf_pid" 2>/dev/null || true
wait "$idf_pid" 2>/dev/null || true

# Strip ANSI colours from Unity output.
sed -E 's/\x1b\[[0-9;]*m//g' "$log" | grep -E ":(PASS|FAIL|IGNORE)|^decoded |^soak: |Tests .* Failures .* Ignored|ALZAK_TESTS_DONE|Guru Meditation|abort\(\)|panic" || true

if [[ $finished -ne 1 ]]; then
  echo "TESTS DID NOT FINISH within ${timeout_s}s, full log: $log" >&2
  exit 3
fi
grep -q "ALZAK_TESTS_DONE failures=0" "$log"
