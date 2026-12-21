#!/usr/bin/env bash
# On-board acceptance test of the M1 REST API (plan §8) against a connected Atom Echo.
# Run it yourself: it reads the API tokens from the USB console ("secrets") and uses them
# without printing them. Opening the serial port restarts the device.
#
# Usage: scripts/m1_board_test.sh [-p PORT] [-a ADDRESS]
#   -p PORT     serial port (default: the first /dev/cu.usbserial-*)
#   -a ADDRESS  device IP (default: read from the console "wifi" command)
# Needs: the device on Wi-Fi and reachable from this computer (no client isolation).
# Leaves the converted takes from sounds/16k in the device library (category "takes").
set -uo pipefail
export LC_ALL=C

root="$(cd "$(dirname "$0")/.." && pwd)"
port=""
addr=""
while getopts "p:a:h" opt; do
  case $opt in
    p) port=$OPTARG ;;
    a) addr=$OPTARG ;;
    *) sed -n '2,10p' "$0"; exit 0 ;;
  esac
done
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

# call METHOD PATH TOKEN [curl args] → CODE, TIME, BODY, HEADERS
call() {
  local method=$1 path=$2 token=$3
  shift 3
  local auth=()
  [[ -n "$token" ]] && auth=(-H "Authorization: Bearer $token")
  local out
  out=$(curl -s -m 20 -D "$tmp/headers" -o "$tmp/body" -w '%{http_code} %{time_total}' \
    -X "$method" ${auth[@]+"${auth[@]}"} "$@" "$base$path") || true
  CODE=${out%% *}
  TIME=${out##* }
  BODY=$(cat "$tmp/body" 2>/dev/null || true)
  HEADERS=$(cat "$tmp/headers" 2>/dev/null || true)
}

expect() { # name expected-code
  if [[ "$CODE" == "$2" ]]; then
    pass=$((pass + 1)); printf 'PASS  %-50s %s  %.3fs\n' "$1" "$CODE" "$TIME"
  else
    fail=$((fail + 1)); printf 'FAIL  %-50s got %s, want %s  %s\n' "$1" "$CODE" "$2" "${BODY:0:120}"
  fi
}

ok() { # name condition-result detail
  if [[ "$2" == 1 ]]; then pass=$((pass + 1)); printf 'PASS  %-50s %s\n' "$1" "$3"
  else fail=$((fail + 1)); printf 'FAIL  %-50s %s\n' "$1" "$3"; fi
}

field() { python3 -c "import json,sys; d=json.load(sys.stdin); print($1)" <<<"$BODY" 2>/dev/null || echo "?"; }

status() { call GET /status "$PLAYER_TOKEN"; }

wait_idle() { # timeout-seconds
  local i
  for ((i = 0; i < $1 * 5; i++)); do
    status
    [[ "$(field 'd["player"]["state"]')" == idle ]] && return 0
    sleep 0.2
  done
  return 1
}

echo "Device http://$addr"
call GET /status ""; expect "no token → 401" 401
call GET /status "0000000000000000000000000000000"; expect "wrong token → 401" 401
status; expect "status with the player token" 200
heap_start=$(field 'd["heap"]["free"]')
under_start=$(field 'd["audio"]["underruns"]')
vol_start=$(field 'd["volume"]')
call PUT /sounds/take_x "$PLAYER_TOKEN" -H 'Content-Type: audio/mpeg' --data-binary @"$root/sounds/16k/take_092502.mp3"
expect "player token cannot upload → 403" 403

uploaded=0
slowest=0
for f in "$root"/sounds/16k/*.mp3; do
  id=$(basename "$f" .mp3)
  call PUT "/sounds/$id?category=takes&title=$id" "$ADMIN_TOKEN" -H 'Content-Type: audio/mpeg' --data-binary @"$f"
  if [[ "$CODE" == 201 || "$CODE" == 200 ]]; then
    uploaded=$((uploaded + 1))
    slowest=$(python3 -c "print(max($slowest, $TIME))")
  else
    expect "upload $id" 201
  fi
done
ok "upload of the converted takes" "$([[ $uploaded -gt 0 ]] && echo 1)" "$uploaded uploaded, slowest ${slowest}s"
call PUT /sounds/bad_wav "$ADMIN_TOKEN" -H 'Content-Type: audio/mpeg' --data-binary @"$root/alzak-fw/main/assets/test_phrase.wav"
expect "WAV sent as MP3 → 415" 415
call PUT /sounds/bad_type "$ADMIN_TOKEN" -H 'Content-Type: text/plain' --data-binary 'hello'
expect "wrong content type → 415" 415
call PUT "/sounds/../status" "$ADMIN_TOKEN" --path-as-is -H 'Content-Type: audio/mpeg' --data-binary 'x'
expect "path traversal → 400" 400
call GET /sounds "$PLAYER_TOKEN"
ok "library lists the uploads" "$([[ "$(field 'len(d["sounds"])')" -ge $uploaded ]] && echo 1)" "$(field 'len(d["sounds"])') sounds"

call POST /play "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"id":"take_092502"}'
expect "play → 202 (request to answer, plan ≤ 500 ms to sound)" 202
dups=0
for _ in 1 2 3 4 5 6 7 8 9; do
  call POST /play "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"id":"take_092502"}'
  [[ "$CODE" == 429 ]] && dups=$((dups + 1))
done
ok "9 more requests for the same id → 429" "$([[ $dups == 9 ]] && echo 1)" "$dups of 9 refused"
sleep 0.3
call POST /stop "$PLAYER_TOKEN"; expect "stop → 200" 200
t0=$(python3 -c 'import time; print(time.time())')
wait_idle 2
ok "idle after stop" "$([[ "$(field 'd["player"]["state"]')" == idle ]] && echo 1)" \
  "$(python3 -c "import time; print(f'{time.time()-$t0:.2f} s incl. HTTP polling')")"

call POST /play "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"id":"take_092534","priority":"high"}'
expect "play high priority → 202" 202
wait_idle 8
call POST /play "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"id":"take_092534"}'
expect "same id right after completing → 429 cooldown" 429
ok "cooldown answer has Retry-After" "$(grep -qi '^retry-after:' <<<"$HEADERS" && echo 1)" "$(field 'd.get("error")')"

call PATCH /settings "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"muted":true}'
expect "mute → 200" 200
call POST /play "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"category":"takes"}'
expect "play while muted → 409" 409
call PATCH /settings "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"muted":false,"volume":30}'
expect "unmute and volume 30 → 200" 200
status
ok "status shows volume 30, not muted" "$([[ "$(field 'd["volume"]')/$(field 'd["muted"]')" == 30/False ]] && echo 1)" ""
call PATCH /settings "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d "{\"volume\":$vol_start}"

# Upload while a clip plays: count audio dropouts (known risk, see README)
status; under_before=$(field 'd["audio"]["underruns"]')
call POST /play "$PLAYER_TOKEN" -H 'Content-Type: application/json' -d '{"id":"take_094127"}'
call PUT "/sounds/take_094108?category=takes&title=take_094108" "$ADMIN_TOKEN" -H 'Content-Type: audio/mpeg' \
  --data-binary @"$root/sounds/16k/take_094108.mp3"
up_code=$CODE
wait_idle 10
under_after=$(field 'd["audio"]["underruns"]')
printf 'INFO  %-50s upload %s, underruns +%s\n' "upload during playback" "$up_code" "$((under_after - under_before))"

call DELETE /sounds/take_093955 "$ADMIN_TOKEN"; expect "delete → 204" 204
call DELETE /sounds/take_093955 "$ADMIN_TOKEN"; expect "delete again → 404" 404
call PUT "/sounds/take_093955?category=takes&title=take_093955" "$ADMIN_TOKEN" -H 'Content-Type: audio/mpeg' \
  --data-binary @"$root/sounds/16k/take_093955.mp3"
expect "upload it again → 201" 201

status
printf 'INFO  %-50s %s → %s B, underruns %s → %s\n' "heap free, audio underruns" "$heap_start" \
  "$(field 'd["heap"]["free"]')" "$under_start" "$(field 'd["audio"]["underruns"]')"
echo "Result: $pass passed, $fail failed"
[[ $fail -eq 0 ]]
