#!/usr/bin/env bash
# On-board acceptance test of network updates (plan M3, §8) against a connected Atom Echo that
# runs firmware built with sdkconfig.ota_signed. Run it yourself: it reads the API tokens from the
# USB console ("secrets") and uses them without printing them. Opening the serial port restarts
# the device. Takes a few minutes: every upload sends about 1.4 MB.
#
# Usage: scripts/ota_board_test.sh [-p PORT] [-a ADDRESS] [-i SIGNED] [-u UNSIGNED] [-r ROLLBACK]
#   -i SIGNED    signed image to install (default: alzak-fw/build-bt/alzak-signed.bin)
#   -u UNSIGNED  the same image unsigned (default: alzak-fw/build-bt/alzak.bin)
#   -r ROLLBACK  optional signed image built with CONFIG_ALZAK_OTA_TEST_FAIL_SELFTEST: it must
#                fail its self-test after the restart and the device must return
set -uo pipefail
export LC_ALL=C

root="$(cd "$(dirname "$0")/.." && pwd)"
port=""
addr=""
signed="$root/alzak-fw/build-bt/alzak-signed.bin"
unsigned="$root/alzak-fw/build-bt/alzak.bin"
rollback=""
while getopts "p:a:i:u:r:h" opt; do
  case $opt in
    p) port=$OPTARG ;;
    a) addr=$OPTARG ;;
    i) signed=$OPTARG ;;
    u) unsigned=$OPTARG ;;
    r) rollback=$OPTARG ;;
    *) sed -n '2,13p' "$0"; exit 0 ;;
  esac
done
[[ -f "$signed" ]] || { echo "no signed image $signed (scripts/ota_sign.sh)" >&2; exit 2; }
[[ -f "$unsigned" ]] || { echo "no unsigned image $unsigned" >&2; exit 2; }
[[ -n "$port" ]] || port=$(ls /dev/cu.usbserial-* 2>/dev/null | head -1)
[[ -n "$port" ]] || { echo "no serial port found" >&2; exit 2; }

set +u
# shellcheck disable=SC1090
source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" >/dev/null
set -u

echo "Reading tokens and address from $port (the device restarts)..."
creds=$(python - "$port" <<'PY'
import re, shlex, sys, time, serial
s = serial.Serial(); s.port = sys.argv[1]; s.baudrate = 115200; s.timeout = 0.05
s.dtr = False; s.rts = False; s.open()
ansi = re.compile(r'\x1b\[[0-9;]*[A-Za-z]')
def read_until(pat, sec):
    end = time.time() + sec; buf = ''
    while time.time() < end:
        buf += ansi.sub('', s.read(4096).decode('utf-8', 'replace'))
        if re.search(pat, buf):
            break
    return buf
read_until(r'network: connected, address', 45)
time.sleep(0.3)
s.write(b'secrets\r\n'); out = read_until(r'admin token[^\n]*\n', 5)
s.write(b'wifi\r\n'); out += read_until(r'setup AP:', 5)
s.close()
p = re.search(r'player token[^:]*: ([0-9a-f]{32})', out)
a = re.search(r'admin token[^:]*: ([0-9a-f]{32})', out)
ip = re.search(r'\bip ([0-9.]+)', out)
print('PLAYER_TOKEN=' + shlex.quote(p.group(1) if p else ''))
print('ADMIN_TOKEN=' + shlex.quote(a.group(1) if a else ''))
print('DEV_IP=' + shlex.quote(ip.group(1) if ip else ''))
PY
)
eval "$creds"
unset creds
[[ -n "$addr" ]] || addr=$DEV_IP
if [[ -z "$PLAYER_TOKEN" || -z "$ADMIN_TOKEN" || -z "$addr" ]]; then
  echo "could not read the tokens or the address (is the device on Wi-Fi?)" >&2
  exit 2
fi

base="http://$addr/api/v1"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
pass=0
fail=0

call() { # METHOD PATH TOKEN [curl args] → CODE, BODY
  local method=$1 path=$2 token=$3
  shift 3
  local auth=()
  [[ -n "$token" ]] && auth=(-H "Authorization: Bearer $token")
  CODE=$(curl -s -m 240 -o "$tmp/body" -w '%{http_code}' -X "$method" ${auth[@]+"${auth[@]}"} "$@" \
    "$base$path") || true
  BODY=$(cat "$tmp/body" 2>/dev/null || true)
}
upload() { # FILE TOKEN
  call POST /ota "$2" -H 'Content-Type: application/octet-stream' --data-binary @"$1"
}
expect() { # name expected-code [expected-error]
  local err
  err=$(python3 -c 'import json,sys; print(json.load(sys.stdin).get("error",""))' <<<"$BODY" 2>/dev/null || true)
  if [[ "$CODE" == "$2" && ( -z "${3:-}" || "$err" == "$3" ) ]]; then
    pass=$((pass + 1)); printf 'PASS  %-55s %s %s\n' "$1" "$CODE" "$err"
  else
    fail=$((fail + 1)); printf 'FAIL  %-55s got %s %s, want %s %s\n' "$1" "$CODE" "$err" "$2" "${3:-}"
  fi
}
ok() { # name 0|1 detail
  if [[ "$2" == 1 ]]; then pass=$((pass + 1)); printf 'PASS  %-55s %s\n' "$1" "$3"
  else fail=$((fail + 1)); printf 'FAIL  %-55s %s\n' "$1" "$3"; fi
}
field() { python3 -c "import json,sys; d=json.load(sys.stdin); print($1)" <<<"$BODY" 2>/dev/null || echo "?"; }
status() { call GET /status "$PLAYER_TOKEN"; }
# Waits until the device answers after a restart and reports a partition other than $1.
wait_restart() { # previous-partition seconds
  local i
  sleep 8
  for ((i = 0; i < $2; i += 3)); do
    status
    if [[ "$CODE" == 200 && "$(field 'd["firmware"]["partition"]')" != "$1" ]]; then return 0; fi
    sleep 3
  done
  return 1
}

echo "Device http://$addr"
status
[[ "$(field 'd["firmware"]["updates"]')" == True ]] || {
  echo "this firmware does not accept updates: build with sdkconfig.ota_signed and flash it over USB" >&2
  exit 2
}
part0=$(field 'd["firmware"]["partition"]')
ver0=$(field 'd["version"]')
sounds0=$(field 'd["storage"]["sounds"]')
echo "INFO  running $ver0 from $part0, $sounds0 sounds"

head -c 4096 /dev/urandom >"$tmp/garbage.bin"
upload "$tmp/garbage.bin" "$ADMIN_TOKEN"; expect "random data → 415" 415 unsupported_format
upload "$tmp/garbage.bin" "$PLAYER_TOKEN"; expect "player token → 403" 403 forbidden
upload "$unsigned" "$ADMIN_TOKEN"; expect "unsigned image → 400 (no signature)" 400 invalid_image
python3 - "$signed" "$tmp/damaged.bin" <<'PY'
import sys
d = bytearray(open(sys.argv[1], 'rb').read()); d[len(d) // 2] ^= 1
open(sys.argv[2], 'wb').write(d)
PY
upload "$tmp/damaged.bin" "$ADMIN_TOKEN"; expect "signed image with one bit flipped → 400" 400 invalid_image
curl -s -m 3 -o /dev/null --limit-rate 50k -X POST -H "Authorization: Bearer $ADMIN_TOKEN" \
  -H 'Content-Type: application/octet-stream' --data-binary @"$signed" "$base/ota" || true
sleep 6
status
ok "interrupted upload: same firmware, device answers" \
  "$([[ "$CODE" == 200 && "$(field 'd["firmware"]["partition"]')" == "$part0" ]] && echo 1 || echo 0)" \
  "partition $(field 'd["firmware"]["partition"]')"

upload "$signed" "$ADMIN_TOKEN"; expect "signed image → 200, restarting" 200
if wait_restart "$part0" 90; then
  part1=$(field 'd["firmware"]["partition"]')
  ok "new firmware runs from the other slot" 1 "$part0 → $part1, version $(field 'd["version"]')"
  ok "new firmware confirmed itself" "$([[ "$(field 'd["firmware"]["pending_verify"]')" == False ]] && echo 1 || echo 0)" \
    "pending_verify $(field 'd["firmware"]["pending_verify"]')"
  ok "sounds kept" "$([[ "$(field 'd["storage"]["sounds"]')" == "$sounds0" ]] && echo 1 || echo 0)" \
    "$sounds0 → $(field 'd["storage"]["sounds"]')"
else
  part1=$part0
  ok "new firmware runs from the other slot" 0 "no answer with a new partition within 90 s"
fi

if [[ -n "$rollback" ]]; then
  upload "$rollback" "$ADMIN_TOKEN"; expect "rollback test image → 200" 200
  sleep 20 # the test image starts, fails its self-test and restarts into the previous firmware
  status
  ok "device returned to the previous firmware" \
    "$([[ "$CODE" == 200 && "$(field 'd["firmware"]["partition"]')" == "$part1" ]] && echo 1 || echo 0)" \
    "partition $(field 'd["firmware"]["partition"]'), rolled_back $(field 'd["firmware"]["rolled_back"]')"
  ok "sounds kept after the rollback" "$([[ "$(field 'd["storage"]["sounds"]')" == "$sounds0" ]] && echo 1 || echo 0)" \
    "$(field 'd["storage"]["sounds"]') sounds"
fi

echo "Result: $pass passed, $fail failed"
[[ $fail -eq 0 ]]
