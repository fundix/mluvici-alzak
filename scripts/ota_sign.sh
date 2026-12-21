#!/usr/bin/env bash
# Signs a built firmware image for a network update (plan M3) and checks the signature.
# Usage: scripts/ota_sign.sh [BUILD_DIR]   (default: alzak-fw/build-bt)
# Key: ALZAK_OTA_KEY, default ~/.alzak/ota_signing_key.pem (scripts/ota_keygen.sh).
# Output: BUILD_DIR/alzak-signed.bin, to upload in the web admin section or with
#   curl -H "Authorization: Bearer $ADMIN_TOKEN" -H 'Content-Type: application/octet-stream' \
#        --data-binary @alzak-signed.bin http://<address>/api/v1/ota
set -euo pipefail

# First, before any variable of this script: the activation script sets its own variables.
# Always the espsecure of ESP-IDF 6.1.1, not another one on PATH.
ota_arg="${1:-}"
set +u
# shellcheck disable=SC1090
source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" >/dev/null
set -u

ota_root="$(cd "$(dirname "$0")/.." && pwd)"
ota_build="${ota_arg:-$ota_root/alzak-fw/build-bt}"
ota_key="${ALZAK_OTA_KEY:-$HOME/.alzak/ota_signing_key.pem}"
ota_in="$ota_build/alzak.bin"
ota_out="$ota_build/alzak-signed.bin"

[[ -f "$ota_key" ]] || { echo "no signing key at $ota_key: run scripts/ota_keygen.sh once" >&2; exit 2; }
[[ -f "$ota_in" ]] || { echo "no $ota_in: build the firmware first" >&2; exit 2; }
if ! grep -q 'define CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT 1' "$ota_build/config/sdkconfig.h" 2>/dev/null; then
  echo "$ota_build is built without sdkconfig.ota_signed: a device running it would refuse every update" >&2
  exit 2
fi

espsecure sign-data --version 1 --keyfile "$ota_key" --output "$ota_out" "$ota_in" >/dev/null 2>&1
espsecure verify-signature --version 1 --keyfile "$ota_key" "$ota_out" >/dev/null 2>&1
echo "signed: $ota_out ($(wc -c <"$ota_out" | tr -d ' ') bytes)"
