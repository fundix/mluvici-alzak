#!/usr/bin/env bash
# One-time: creates the signing key for network updates (plan M3) and the public key the firmware
# checks against. Run it yourself, once.
#   private key: ~/.alzak/ota_signing_key.pem (outside the repository, mode 600; keep a backup,
#                without it updates need one USB flash with a new key)
#   public key:  alzak-fw/ota_verification_key.bin (may be committed)
# Never overwrites an existing key. Override the paths with ALZAK_OTA_KEY / ALZAK_OTA_PUBKEY.
set -euo pipefail

# First, before any variable of this script: the activation script sets its own variables
# (it reused "key"). Always the espsecure of ESP-IDF 6.1.1: another one on PATH (e.g. Homebrew)
# writes the public key in another format.
set +u
# shellcheck disable=SC1090
source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" >/dev/null
set -u

ota_root="$(cd "$(dirname "$0")/.." && pwd)"
ota_key="${ALZAK_OTA_KEY:-$HOME/.alzak/ota_signing_key.pem}"
ota_pub="${ALZAK_OTA_PUBKEY:-$ota_root/alzak-fw/ota_verification_key.bin}"

case "$ota_key" in
  /*) ;;
  *) echo "give the signing key as an absolute path: $ota_key" >&2; exit 2 ;;
esac
case "$ota_key" in
  "$ota_root"/*) echo "the signing key must not be inside the repository: $ota_key" >&2; exit 2 ;;
esac

if [[ -e "$ota_key" ]]; then
  echo "signing key already exists: $ota_key (not overwritten)"
else
  mkdir -p "$(dirname "$ota_key")"
  chmod 700 "$(dirname "$ota_key")"
  (umask 077 && espsecure generate-signing-key --version 1 "$ota_key" >/dev/null 2>&1)
  chmod 600 "$ota_key"
  echo "created the signing key $ota_key: back it up somewhere safe, never into the repository"
fi

# As ESP-IDF does it: without --version the key comes out raw, 64 bytes (X and Y of NIST P-256).
espsecure extract-public-key --keyfile "$ota_key" "$ota_pub" >/dev/null 2>&1
ota_size=$(wc -c <"$ota_pub" | tr -d ' ')
[[ "$ota_size" == 64 ]] || { echo "unexpected public key size $ota_size (want 64 raw bytes): $ota_pub" >&2; exit 2; }
echo "public key for the firmware: $ota_pub"
echo "next: build with sdkconfig.ota_signed, flash once over USB, then sign updates with scripts/ota_sign.sh"
