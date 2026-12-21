#!/usr/bin/env bash
# Upload sound files to a connected Atom Echo and keep the title and category each sound
# already has there (PUT /sounds/{id} without them resets the title to the ID).
# Run it yourself: unless ALZAK_TOKEN holds the admin token, it reads the token from the
# USB console ("secrets") without printing it. Opening the serial port restarts the device.
#
# Usage: scripts/upload_sounds.sh [-p PORT] [-a ADDRESS] [-n] [FILE ...]
#   FILE        MP3 files named <id>.mp3 (default: sounds/16k/*.mp3)
#   -p PORT     serial port (default: the first /dev/cu.usbserial-*)
#   -a ADDRESS  device IP (default: read from the console "wifi" command)
#   -n          also upload sounds the device does not have yet (category "takes")
set -uo pipefail
export LC_ALL=C

root="$(cd "$(dirname "$0")/.." && pwd)"
port=""
addr=""
add_new=0
while getopts "p:a:nh" opt; do
  case $opt in
    p) port=$OPTARG ;;
    a) addr=$OPTARG ;;
    n) add_new=1 ;;
    *) sed -n '2,11p' "$0"; exit 0 ;;
  esac
done
shift $((OPTIND - 1))
files=("$@")
[[ ${#files[@]} -gt 0 ]] || files=("$root"/sounds/16k/*.mp3)

ADMIN_TOKEN=${ALZAK_TOKEN:-}
if [[ -z "$ADMIN_TOKEN" || -z "$addr" ]]; then
  [[ -n "$port" ]] || port=$(ls /dev/cu.usbserial-* 2>/dev/null | head -1)
  [[ -n "$port" ]] || { echo "no serial port found; set ALZAK_TOKEN and pass -a" >&2; exit 2; }
  set +u
  # shellcheck disable=SC1090
  source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" >/dev/null
  set -u
  echo "Reading the admin token and address from $port (the device restarts)..."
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
a = re.search(r'admin token[^:]*: ([0-9a-f]{32})', out)
ip = re.search(r'\bip ([0-9.]+)', out)
print('DEV_TOKEN=' + shlex.quote(a.group(1) if a else ''))
print('DEV_IP=' + shlex.quote(ip.group(1) if ip else ''))
PY
)
  eval "$creds"
  unset creds
  [[ -n "$ADMIN_TOKEN" ]] || ADMIN_TOKEN=$DEV_TOKEN
  [[ -n "$addr" ]] || addr=$DEV_IP
  unset DEV_TOKEN
fi
if [[ -z "$ADMIN_TOKEN" || -z "$addr" ]]; then
  echo "could not read the admin token or the address (is the device on Wi-Fi?)" >&2
  exit 2
fi

base="http://$addr/api/v1"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# The header goes to curl from a file, so the token stays out of the process list.
printf 'Authorization: Bearer %s\n' "$ADMIN_TOKEN" >"$tmp/auth"
unset ADMIN_TOKEN

req() { # METHOD PATH [curl args] → CODE, response body in $tmp/body
  CODE=$(curl -s -m 30 -o "$tmp/body" -w '%{http_code}' -H @"$tmp/auth" -X "$1" "${@:3}" "$base$2") || CODE=000
}

req GET /sounds
if [[ "$CODE" != 200 ]]; then
  echo "GET /sounds failed: $CODE $(head -c 200 "$tmp/body")" >&2
  exit 1
fi
cp "$tmp/body" "$tmp/library.json"

meta() { # ID → URL-encoded "title<TAB>category" of the sound on the device, empty if absent
  python3 - "$tmp/library.json" "$1" <<'PY'
import json, sys, urllib.parse as u
for s in json.load(open(sys.argv[1], encoding="utf-8"))["sounds"]:
    if s["id"] == sys.argv[2]:
        print(u.quote(s["title"], safe="") + "\t" + u.quote(s["category"], safe=""))
PY
}

echo "Device http://$addr"
printf '%-16s %5s  %s\n' "id" "code" "result"
ok=0
bad=0
for f in "${files[@]}"; do
  id=$(basename "$f" .mp3)
  if [[ ! -f "$f" || "$f" != *.mp3 || ! "$id" =~ ^[a-z0-9_-]{1,48}$ ]]; then
    echo "skip: $f is not an <id>.mp3 file" >&2
    bad=$((bad + 1))
    continue
  fi
  m=$(meta "$id")
  if [[ -n "$m" ]]; then
    query="title=${m%%$'\t'*}&category=${m##*$'\t'}"
  elif [[ $add_new -eq 1 ]]; then
    query="title=$id&category=takes"
  else
    printf '%-16s %5s  %s\n' "$id" "-" "not on the device, skipped (-n uploads it)"
    continue
  fi
  for _ in 1 2 3; do
    req PUT "/sounds/$id?$query" -H 'Content-Type: audio/mpeg' --data-binary @"$f"
    [[ "$CODE" == 409 ]] || break
    sleep 4 # the sound plays, waits in the queue, or another upload runs
  done
  case $CODE in
    200) result="replaced, title and category kept"; ok=$((ok + 1)) ;;
    201) result="added to category takes"; ok=$((ok + 1)) ;;
    *) result="failed: $(head -c 160 "$tmp/body")"; bad=$((bad + 1)) ;;
  esac
  printf '%-16s %5s  %s\n' "$id" "$CODE" "$result"
done
echo "$ok uploaded, $bad failed"
[[ $bad -eq 0 ]]
