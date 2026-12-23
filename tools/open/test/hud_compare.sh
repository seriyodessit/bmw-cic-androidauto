#!/bin/bash
# hud-draw rc1 host test: the car's libcicaa source (hudlog rc3 = git e61-hudlog-rc3, sha 40f3f2b2) vs this
# tree, compiled on the host (sd_host_test.c includes aa_core.c), with the car's settings (aaaudio.on,
# mic.txt on, gps.txt off, wide.on, nav.txt on) and a fixed channel-8 sequence with real values from
# car log 20261130m (STATUS, TURN_EVENT, DISTANCE_EVENTs, roundabout, STATUS inactive).
#   tools/open/test/hud_compare.sh [old_tree] [new_tree]
# Must hold:
#  - hud.txt absent / "off" / "default" / unknown word: SD bytes AND the whole log are identical to rc3 (street names: length only);
#  - hud.txt "on"/"test" with nav.txt on: SD identical, log = rc3 log + lines starting with "HUD " only;
#  - hud.txt "on" without nav.txt: SD = rc3-without-nav.txt + one channel-8 descriptor = rc3 with nav.txt on;
#  - "on": expected dry frames (turn-left 260 m, roundabout exit 1 angle 90, clear on foreground loss,
#    clear when AA navigation stops); every HUD line says nothing is sent.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
if [ -n "${1:-}" ]; then OLD=$(cd "$1" && pwd); else OLD=$W/oldsrc; mkdir -p "$OLD"; git -C "$R" archive e61-hudlog-rc3 src | tar -x -C "$OLD"; fi
NEW=$(cd "${2:-$R}" && pwd)
MB=${MBEDTLS_DIR:-$R/third_party/mbedtls}
[ -f "$MB/include/mbedtls/ssl.h" ] || { echo "need mbed TLS headers (MBEDTLS_DIR)"; exit 1; }
SET=$W/aap
build() {  # build <tree> <out>
  mkdir -p "$W/inc.$2"
  sed "s|^#define AAP_DIR .*|#define AAP_DIR \"$SET\"|" "$1/src/common/aap_paths.h" > "$W/inc.$2/aap_paths.h"
  gcc -std=gnu99 -O0 -w -pthread -I"$W/inc.$2" -I"$1/src/libcicaa" -I"$1/src/common" -I"$MB/include" \
      '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>' -o "$W/$2" "$R/tools/open/test/sd_host_test.c" \
      -Wl,--unresolved-symbols=ignore-all
}
build "$OLD" old; build "$NEW" new
fails=0
CAR=(aaaudio.on=- mic.txt=on gps.txt=off wide.on=-)
setf() { rm -rf "$SET"; mkdir -p "$SET"; for f in "$@"; do printf '%s\n' "${f#*=}" > "$SET/${f%%=*}"; done; }
sdhex() { grep '^SDHEX ' "$1" | cut -d' ' -f2; }
logs() { grep '^LOG ' "$1" | grep -v 'AA video margins' || true; }   # margins line is identical anyway, kept out of nothing
# rc3 logged street names; since "no street names" only their length, and no raw bytes
old_log() { perl -ne 'next if /^SDHEX|^LOG NAV raw/; s/(\d)="([^"]*)"/"$1=str[".length($2)."]"/ge if /NAV rx/; print' "$1"; }
ok() { echo "   ok  : $*"; }
bad() { echo "   FAIL: $*"; fails=$((fails + 1)); }
same() {  # same <name> <files...> : old and new identical (SD + full log)
  local name=$1; shift; setf "$@"
  "$W/old" 0 0 nav > "$W/o.txt"; "$W/new" 0 0 nav > "$W/n.txt"
  echo "== $name (files: $*)"
  [ "$(sdhex "$W/o.txt")" = "$(sdhex "$W/n.txt")" ] && ok "SD identical ($(( $(sdhex "$W/o.txt" | wc -c) / 2 - 6 )) byte body)" || bad "SD differs"
  if cmp -s <(old_log "$W/o.txt") <(grep -v '^SDHEX' "$W/n.txt"); then ok "full output identical ($(grep -c '^LOG ' "$W/n.txt") log lines, $(grep -c 'NAV rx' "$W/n.txt") NAV rx)"
  else bad "output differs"; diff <(old_log "$W/o.txt") <(grep -v '^SDHEX' "$W/n.txt") | head -5; fi
  ! grep -q 'HUD ' "$W/n.txt" && ok "no HUD line" || bad "HUD line without hud.txt"
}
same "car today: nav.txt on, no hud.txt"  "${CAR[@]}" nav.txt=on
same "nav.txt on, hud.txt off"            "${CAR[@]}" nav.txt=on hud.txt=off
same "nav.txt on, hud.txt default"        "${CAR[@]}" nav.txt=on hud.txt=default
same "nav.txt on, hud.txt garbage"        "${CAR[@]}" nav.txt=on hud.txt=onx
same "no nav.txt, no hud.txt"             "${CAR[@]}"
same "no nav.txt, hud.txt off"            "${CAR[@]}" hud.txt=off

added() {  # added <name> <mode> : new = old + HUD lines only
  local name=$1 mode=$2; shift 2; setf "${CAR[@]}" nav.txt=on "hud.txt=$mode"
  "$W/old" 0 0 nav > "$W/o.txt"; "$W/new" 0 0 nav > "$W/n.txt"
  echo "== $name (nav.txt on, hud.txt \"$mode\")"
  [ "$(sdhex "$W/o.txt")" = "$(sdhex "$W/n.txt")" ] && ok "SD identical to rc3 with nav.txt on" || bad "SD differs"
  if cmp -s <(old_log "$W/o.txt") <(grep -v '^SDHEX' "$W/n.txt" | grep -v '^LOG HUD '); then ok "log = rc3 log + $(grep -c '^LOG HUD ' "$W/n.txt") HUD lines, nothing else changed"
  else bad "non-HUD output differs"; diff <(old_log "$W/o.txt") <(grep -v '^SDHEX' "$W/n.txt" | grep -v '^LOG HUD ') | head -5; fi
  grep '^LOG HUD ' "$W/n.txt" | sed 's/^LOG /     /' | cut -c1-200
  for want in "$@"; do grep -q -- "$want" "$W/n.txt" && ok "has: $want" || bad "missing: $want"; done
  [ "$(grep '^LOG HUD dry #' "$W/n.txt" | grep -vc 'NOT SENT')" = 0 ] && ok "every frame line says NOT SENT" || bad "frame without NOT SENT"
}
added "hud on"   "on"   'HUD cfg: on' 'turn-left dist="260" unit="m"' 'roundabout exit=1 angle=90 ccw' 'text ComingStreet "1"' \
                        'dist="1.5" unit="km"' 'clear (AA left the foreground)' 'clear (AA navigation stopped)' 'HUD dry summary'
added "hud test" "test" 'HUD cfg: test' 'HUD dry summary'
added "hud on fg=any" "on fg=any" 'fg=any'

# hud.txt on WITHOUT nav.txt: SD must equal rc3's SD with nav.txt on (channel 8 ENUM 500 ms 64x64)
echo "== hud.txt on, no nav.txt: channel 8 declared by hud.txt"
setf "${CAR[@]}" nav.txt=on; "$W/old" 0 0 > "$W/o.txt"
setf "${CAR[@]}" hud.txt=on; "$W/new" 0 0 nav > "$W/n.txt"
[ "$(sdhex "$W/o.txt")" = "$(sdhex "$W/n.txt")" ] && ok "SD = rc3 with nav.txt on (byte for byte)" || bad "SD differs from rc3+nav.txt on"
grep -q 'declared by hud.txt' "$W/n.txt" && ok "log says channel 8 declared by hud.txt" || bad "no cfg line"
[ $fails = 0 ] || { echo "HUD COMPARE: $fails FAILED"; exit 1; }
echo "HUD COMPARE OK (old $OLD, new $NEW)"
