#!/bin/bash
# make_stick.sh: assemble USB stick folders for the E61 CIC (glovebox USB, /fs/usb0).
#
#   tools/stick/make_stick.sh            -> out/stick-v1           DRYRUN  (first stick!)
#                                           out/stick-v1-install   INSTALL
#                                           out/stick-v1-uninstall UNINSTALL
#   ALLOW_MISSING=1 tools/stick/make_stick.sh   build even if binaries are missing
#                                           (the DRYRUN stick then still backs up and
#                                           lists the CIC, then stops at PAYLOAD_MISSING)
#   LOGS=0 ...                              do not put AAP/logs.on on the sticks
#
# Inputs (out/open/): AAPlugin.so AAPlugin.xml AAPlugin.manifest (agent B),
#                     libcicaa.so cicaalive dspload (agent A); certs/AAHU.CRT/.KEY.
# Copy the CONTENT of ONE folder to the root of a FAT32 stick (keep AABACKUP/ on the
# stick between runs: it is the pre-install backup used by UNINSTALL).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
IN="$ROOT/out/open"
OUT="$ROOT/out"
ENC="$ROOT/tools/encdec_sh.py"
TPL="$ROOT/installer/copie_scr.plain.sh"
LOGS=${LOGS:-1}
VER="$(sed -n 's/^#define AAP_VERSION *"\(.*\)".*/\1/p' "$ROOT/src/common/aap_paths.h")-e61-$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo nogit)"
PAYLOAD="AAPlugin.so AAPlugin.xml AAPlugin.manifest libcicaa.so cicaalive dspload"

missing=""
for f in $PAYLOAD; do [ -s "$IN/$f" ] || missing="$missing $f"; done
if [ -n "$missing" ]; then
  echo "MISSING in $IN:$missing" >&2
  [ "${ALLOW_MISSING:-0}" = 1 ] || { echo "set ALLOW_MISSING=1 to build anyway" >&2; exit 1; }
fi
grep -q $'\r' "$TPL" && { echo "CR line endings in $TPL" >&2; exit 1; }

encode() {  # MODE DESTDIR
  local plain="$OUT/.copie_scr.$1.plain.sh"
  sed -e "s/@MODE@/$1/" -e "s/@VERSION@/$VER/" "$TPL" > "$plain"
  grep -q '@MODE@\|@VERSION@' "$plain" && { echo "placeholder left" >&2; exit 1; }
  python3 -I "$ENC" "$plain" "$2/copie_scr.sh"
  python3 -I "$ENC" "$2/copie_scr.sh" "$OUT/.check.sh"
  cmp -s "$plain" "$OUT/.check.sh" || { echo "encode/decode mismatch ($1)" >&2; exit 1; }
  head -c 10 "$OUT/.check.sh" | grep -q '^#!/bin/ksh' || { echo "bad decoded header" >&2; exit 1; }
  rm -f "$OUT/.check.sh"
  cp "$plain" "$OUT/copie_scr.$1.plain.sh"; rm -f "$plain"
  echo "  copie_scr.sh MODE=$1 encoded, decode verified"
}

payload() {  # DESTDIR
  mkdir -p "$1/AAP"
  for f in $PAYLOAD; do [ -s "$IN/$f" ] && cp "$IN/$f" "$1/AAP/$f"; done
  [ "$LOGS" = 1 ] && echo on > "$1/AAP/logs.on"
  cp "$ROOT/certs/AAHU.CRT" "$1/AAHU.CRT"
  cp "$ROOT/certs/AAHU.KEY" "$1/AAHU.KEY"
  if [ -n "$missing" ]; then echo "missing at build time:$missing" > "$1/AAP/MISSING.TXT"; fi
}

sums() { (cd "$1" && find . -type f ! -name SHA256SUMS.TXT | sort | xargs sha256sum > SHA256SUMS.TXT); }

build() {  # NAME MODE
  local d="$OUT/$1"
  rm -rf "$d"; mkdir -p "$d"
  echo "$d ($2)"
  encode "$2" "$d"
  case "$2" in
    DRYRUN|INSTALL) payload "$d";;
    UNINSTALL)
      echo "AAPlugin uninstall stick $VER" > "$d/AAP_UNINSTALL.TXT"
      mkdir -p "$d/AAP"; [ -s "$IN/dspload" ] && cp "$IN/dspload" "$d/AAP/dspload";;  # only to reboot
  esac
  echo "$2 $VER built $(date -u +%FT%TZ)" > "$d/AASTICK.TXT"
  sums "$d"
}

mkdir -p "$OUT"
build stick-v1 DRYRUN
build stick-v1-install INSTALL
build stick-v1-uninstall UNINSTALL
if [ -s "$IN/AAPlugin.so" ]; then
  kb=$(( ($(stat -c %s "$IN/AAPlugin.so") + $(stat -c %s "$IN/AAPlugin.xml") + $(stat -c %s "$IN/AAPlugin.manifest")) / 1024 ))
  echo "flash payload ${kb} KB (EFS_RO free on this car: 4824 KB, installer keeps 1024 KB margin)"
fi
echo "version $VER; first stick = $OUT/stick-v1 (DRYRUN: writes nothing to the CIC)"
