#!/bin/bash
# mk_update.sh - package a staged update for aapnet.py run-staged (v4.6-net, docs/NET.md).
#   tools/mk_update.sh <outdir> [file...]
# files: basenames from out/open (libcicaa.so cicaalive dspload aapnetd devn-asix-r1.so
#        AAPlugin.so AAPlugin.xml AAPlugin.manifest) or paths to setting files (gps.txt, mic.txt, ...).
#        No files = the whole current build (all eight binaries).
# Result: <outdir>/update.sh + the files + SHA256SUMS.TXT, then on the laptop:
#        python aapnet.py run-staged <outdir> --reboot
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd)
O=$R/out/open
[ $# -ge 1 ] || { sed -n 2,9p "$0"; exit 1; }
D=$1; shift
FILES=("$@")
[ ${#FILES[@]} -gt 0 ] || FILES=(libcicaa.so cicaalive dspload aapnetd devn-asix-r1.so AAPlugin.so AAPlugin.xml AAPlugin.manifest)
VER="$(sed -n 's/^#define AAP_VERSION *"\(.*\)".*/\1/p' "$R/src/common/aap_paths.h")-$(git -C "$R" rev-parse --short HEAD 2>/dev/null || echo nogit)"
# v4.6.2 review: binaries built from uncommitted sources must not carry a clean commit id
[ -z "$(git -C "$R" status --porcelain -- src tools/open tools/openplugin tools/update 2>/dev/null)" ] || VER="$VER-dirty"
# only an older update dir (or nothing) may be replaced: a wrong <outdir> must not wipe e.g. out/open
[ ! -e "$D" ] || [ -f "$D/update.sh" ] || { echo "$D exists and is not an update dir (no update.sh): refusing to delete it" >&2; exit 1; }
# v4.6.2 review: assemble in a temp dir next to <outdir> and move it into place only when complete,
# so an error never leaves a half-filled <outdir> (no update.sh -> next run refuses it; or old files
# mixed with new ones). The old <outdir> stays untouched until the new one is ready.
mkdir -p "$(dirname "$D")"; P=$(cd "$(dirname "$D")" && pwd)/.$(basename "$D").tmp.$$
rm -rf "$P"; mkdir -p "$P"; trap 'rm -rf "$P"' EXIT
FINAL=$D; D=$P
np=0
for f in "${FILES[@]}"; do
  case "$f" in
    */*|*.txt) src=$f;;
    *) src=$O/$f;;
  esac
  [ -s "$src" ] || { echo "missing $src" >&2; exit 1; }
  n=$(basename "$src")
  case "$n" in
    libcicaa.so|cicaalive|dspload|aapnetd|devn-asix-r1.so|AAPlugin.so|AAPlugin.xml|AAPlugin.manifest) ;;
    geom.txt|keymap.txt|vlead_ms.txt|video.txt|driver.txt|gps.txt|idrive.txt|idr_s.txt|mic.txt|vfc.txt|vflush.txt|dspdbg.txt|net.txt|vtrim.txt|vsess.txt|alat.txt|anamorph.txt|nav.txt|hud.txt|daynight.txt) ;;
    *) echo "not an update file: $n" >&2; exit 1;;
  esac
  case "$n" in AAPlugin.*) np=$((np + 1));; esac
  cp "$src" "$D/$n"
done
[ $np = 0 ] || [ $np = 3 ] || { echo "the plugin needs AAPlugin.so + .xml + .manifest together" >&2; exit 1; }
if [ -f "$D/devn-asix-r1.so" ]; then
  echo "fbbea50f1c002d2200fd6f023a9d9ccd  $D/devn-asix-r1.so" | md5sum -c --quiet - || { echo "devn-asix-r1.so is not ASIXR1 (aapnetd would refuse it)" >&2; exit 1; }
fi
sed -e "s/@VERSION@/$VER/" "$R/tools/update/update.sh.in" > "$D/update.sh"
grep -q '@VERSION@' "$D/update.sh" && { echo "placeholder left" >&2; exit 1; }
grep -q $'\r' "$D/update.sh" && { echo "CR in update.sh" >&2; exit 1; }
sh -n "$D/update.sh"
(cd "$D" && sha256sum * > SHA256SUMS.TXT)
mv "$D/SHA256SUMS.TXT" "$D/.SHA256SUMS.TXT"   # not uploaded (dot files are skipped)
rm -rf "$FINAL"; mv "$D" "$FINAL"; trap - EXIT; D=$FINAL
echo "update $VER -> $D:"; ls -l "$D"
