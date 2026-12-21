#!/usr/bin/env bash
# Convert speech recordings to the firmware format (plan §5):
# MP3, mono, 16 kHz, 32 kbit/s CBR, without metadata, peak-normalised.
#
# Usage: scripts/convert_sounds.sh [-o OUT_DIR] [--peak DB | --no-normalize] [--loud] [--wav] [INPUT ...]
#   INPUT           files or directories (default: sounds)
#   -o DIR          output directory (default: sounds/16k)
#   --peak DB       set the peak of the 16 kHz signal to DB dBFS (default -1, like
#                   Audacity's Normalize): quiet takes get louder, all end up similar
#   --no-normalize  keep the level of the source
#   --loud          louder speech for a small speaker: 200 Hz high-pass, compressor and
#                   limiter after normalising; RMS rises by about 6-7 dB at the same peak
#   --wav           also write a 16 kHz mono 16-bit WAV next to each MP3
#
# Output names are valid sound IDs (^[a-z0-9_-]{1,48}$). ElevenLabs exports
# are named take_HHMMSS after their timestamp; rename them to the final ID
# (e.g. tiket.mp3) once you know which phrase each take contains.
set -euo pipefail
export LC_ALL=C  # decimal point in printf/ffprobe output regardless of locale

out_dir="sounds/16k"
write_wav=0
loud=0
peak="-1"
inputs=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    -o) out_dir="$2"; shift 2 ;;
    --peak) peak="$2"; shift 2 ;;
    --no-normalize) peak=""; shift ;;
    --wav) write_wav=1; shift ;;
    --loud) loud=1; shift ;;
    -h|--help) sed -n '2,18p' "$0"; exit 0 ;;
    *) inputs+=("$1"); shift ;;
  esac
done
if [[ -n "$peak" ]] && ! [[ "$peak" =~ ^-[0-9]+(\.[0-9]+)?$ || "$peak" == 0 ]]; then
  echo "--peak takes a level in dBFS of 0 or below, e.g. -1" >&2
  exit 2
fi
if [[ $loud -eq 1 && -z "$peak" ]]; then
  echo "--loud needs normalising, drop --no-normalize" >&2
  exit 2
fi
[[ ${#inputs[@]} -gt 0 ]] || inputs=("sounds")
command -v ffmpeg >/dev/null || { echo "ffmpeg not found (brew install ffmpeg)" >&2; exit 1; }
mkdir -p "$out_dir"

files=()
for input in "${inputs[@]}"; do
  if [[ -d "$input" ]]; then
    while IFS= read -r -d '' f; do files+=("$f"); done < <(
      find "$input" -maxdepth 1 -type f \
        \( -iname '*.mp3' -o -iname '*.wav' -o -iname '*.m4a' -o -iname '*.aif*' \) -print0 | sort -z)
  elif [[ -f "$input" ]]; then
    files+=("$input")
  else
    echo "skip: $input not found" >&2
  fi
done
[[ ${#files[@]} -gt 0 ]] || { echo "no audio files found" >&2; exit 1; }

sound_id() {
  local name="$1"
  if [[ "$name" =~ T([0-9]{2})_([0-9]{2})_([0-9]{2}) ]]; then
    echo "take_${BASH_REMATCH[1]}${BASH_REMATCH[2]}${BASH_REMATCH[3]}"
    return
  fi
  echo "$name" | tr '[:upper:]' '[:lower:]' | sed -E 's/[^a-z0-9_-]+/_/g; s/^_+//; s/_+$//' | cut -c1-48
}

# Peak in dBFS of a file after an optional filter chain (volumedetect, 0.1 dB steps).
peak_db() {
  ffmpeg -nostdin -hide_banner -i "$1" -af "${2:+$2,}volumedetect" -f null - 2>&1 |
    sed -nE 's/.*max_volume: (-?[0-9.]+) dB.*/\1/p'
}
# RMS level in dBFS of a whole file.
rms_db() {
  ffmpeg -nostdin -hide_banner -i "$1" -af "astats=measure_overall=RMS_level:measure_perchannel=none" -f null - 2>&1 |
    sed -nE 's/.*RMS level dB: (-?[0-9.]+).*/\1/p' | tail -1 | xargs printf '%.1f'
}
below() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a < b) }'; }

to16k="aformat=channel_layouts=mono,aresample=16000"
# --loud: the Atom Echo speaker gives no bass, so energy below 200 Hz only costs headroom.
# The compressor (-18 dBFS, 3:1, +15.6 dB make-up) lifts quiet syllables, the limiter
# holds the peaks at -3 dBFS: MP3 coding overshoots a limited signal by up to 1.5 dB.
[[ $loud -eq 1 ]] && to16k="$to16k,highpass=f=200:poles=2"
loud_fx="acompressor=threshold=0.125:ratio=3:attack=5:release=120:knee=4:makeup=6"
loud_fx="$loud_fx,alimiter=limit=0.71:attack=1:release=40:level=false"
printf '%-16s %8s %8s %6s %6s %6s  %s\n' "id" "seconds" "bytes" "gain" "peak" "rms" "source"
for f in "${files[@]}"; do
  base=$(basename "${f%.*}")
  id=$(sound_id "$base")
  if [[ ! "$id" =~ ^[a-z0-9_-]{1,48}$ ]]; then
    echo "skip: cannot derive a valid ID from '$base'" >&2
    continue
  fi
  # Normalise after resampling: the 16 kHz low-pass changes the peak.
  chain="$to16k"
  gain="0"
  if [[ -n "$peak" ]]; then
    src_peak=$(peak_db "$f" "$to16k")
    if [[ -z "$src_peak" ]] || below "$src_peak" -60; then
      echo "$id: no signal above -60 dBFS, level kept" >&2
    else
      gain=$(awk -v t="$peak" -v p="$src_peak" 'BEGIN { printf "%.1f", t - p }')
      chain="$chain,volume=${gain}dB"
    fi
    [[ $loud -eq 1 ]] && chain="$chain,$loud_fx"
  fi
  mp3="$out_dir/$id.mp3"
  ffmpeg -nostdin -loglevel error -y -i "$f" -af "$chain" \
    -ac 1 -ar 16000 -c:a libmp3lame -b:a 32k -map_metadata -1 "$mp3"
  # MP3 coding moves the peak by about ±0.6 dB (quantisation noise, not loudness).
  out_peak=$(peak_db "$mp3" "")
  if [[ $write_wav -eq 1 ]]; then
    ffmpeg -nostdin -loglevel error -y -i "$f" -af "$chain" \
      -ac 1 -ar 16000 -c:a pcm_s16le -map_metadata -1 -bitexact "$out_dir/$id.wav"
  fi
  secs=$(ffprobe -v error -show_entries format=duration -of default=nw=1:nk=1 "$mp3")
  if ! below "$out_peak" -0.2; then
    echo "$id: the MP3 reaches 0 dBFS and may clip, use a lower --peak (e.g. -2)" >&2
  fi
  printf '%-16s %8.2f %8d %+6.1f %6s %6s  %s\n' "$id" "$secs" "$(stat -f%z "$mp3")" "$gain" "$out_peak" \
    "$(rms_db "$mp3")" "$(basename "$f")"
done
