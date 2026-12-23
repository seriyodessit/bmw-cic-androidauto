#!/bin/bash
# make_stick_net.sh: the v4.6-net INSTALL stick (loader4 + AARUN.sh, as the v4.5.2 stick).
#   tools/stick/make_stick_net.sh  -> out/stick-v4.6-net/   (copy its CONTENT to the stick root)
# Needs the build in out/open (tools/open/build_c.sh + tools/openplugin/build_plugin.sh).
# out/net.key is created once (32 random hex chars) and then kept: the same key goes to the
# stick (AANET.KEY -> /mnt/hbdebug/aap/net.key) and to the laptop next to tools/aapnet.py.
# Settings = the v4.5.2 stick's (mic on, idrive "invert pass=3", dspdbg 60) + gps.txt "off".
# AADIAG2.sh is NOT on this stick (the CIC rebooted right after it on 29.11).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
IN=$ROOT/out/open; D=${1:-$ROOT/out/stick-v4.6-net}   # v4.6.1: optional output dir (keeps the rc3 stick dir)
TPL=$ROOT/installer/copie_scr.plain.sh
VER="$(sed -n 's/^#define AAP_VERSION *"\(.*\)".*/\1/p' "$ROOT/src/common/aap_paths.h")-$(git -C "$ROOT" rev-parse --short HEAD)"
PAYLOAD="AAPlugin.so AAPlugin.xml AAPlugin.manifest libcicaa.so cicaalive dspload aapnetd devn-asix-r1.so"
for f in $PAYLOAD; do [ -s "$IN/$f" ] || { echo "missing $IN/$f (build first)" >&2; exit 1; }; done
echo "fbbea50f1c002d2200fd6f023a9d9ccd  $IN/devn-asix-r1.so" | md5sum -c --quiet -
grep -q $'\r' "$TPL" && { echo "CR in $TPL" >&2; exit 1; }
KEY=$ROOT/out/net.key
if [ ! -s "$KEY" ]; then
  (umask 077; head -c 16 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$KEY"; echo >> "$KEY")
  echo "new key $KEY"
fi
grep -Eq '^[0-9a-f]{32}$' "$KEY" || { echo "bad $KEY" >&2; exit 1; }
rm -rf "$D"; mkdir -p "$D/AAP"
cp "$ROOT/installer/loader/loader4.enc" "$D/copie_scr.sh"        # byte-identical to the v4.5.2 stick
sed -e "s/@MODE@/INSTALL/" -e "s/@VERSION@/$VER/" "$TPL" > "$D/AARUN.sh"
grep -q '@MODE@\|@VERSION@' "$D/AARUN.sh" && { echo "placeholder left" >&2; exit 1; }
ksh -n "$D/AARUN.sh"
for f in $PAYLOAD; do cp "$IN/$f" "$D/AAP/$f"; done
echo on > "$D/AAP/logs.on"
cp "$ROOT/certs/AAHU.CRT" "$ROOT/certs/AAHU.KEY" "$D/"
cp "$KEY" "$D/AANET.KEY"
echo on > "$D/mic.txt"
echo "invert pass=3" > "$D/idrive.txt"
echo 60 > "$D/dspdbg.txt"
echo off > "$D/gps.txt"
cp "$ROOT/installer/README_RU.v4.6-net.txt" "$D/README_RU.txt"
echo "INSTALL $VER built $(date -u +%FT%TZ) (loader4 -> AARUN.sh INSTALL)" > "$D/AASTICK.TXT"
(cd "$D" && find . -type f ! -name SHA256SUMS.TXT | sort | xargs sha256sum > SHA256SUMS.TXT)
echo "stick $VER -> $D"
