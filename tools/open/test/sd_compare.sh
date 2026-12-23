#!/bin/bash
# hudlog rc3 host test: SERVICE_DISCOVERY_RESPONSE / VideoConfiguration of two libcicaa source trees
# (default: v4.6.2-rc3 = git e61-v4.6.2-rc3, the source of the car's libcicaa 0759e7d1, vs this tree),
# for the car's settings (aaaudio.on, mic.txt on, no geom/video/anamorph.txt) in each plugin screen mode.
#   tools/open/test/sd_compare.sh [old_tree] [new_tree]
# Must hold: identical bytes in every case without nav.txt (and with nav.txt "off"); with nav.txt "on"
# the new SD = the old SD + exactly one ChannelDescriptor (channel 8), nothing else changed.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
if [ -n "${1:-}" ]; then OLD=$(cd "$1" && pwd); else OLD=$W/oldsrc; mkdir -p "$OLD"; git -C "$R" archive e61-v4.6.2-rc3 src | tar -x -C "$OLD"; fi
NEW=$(cd "${2:-$R}" && pwd)
MB=${MBEDTLS_DIR:-$R/third_party/mbedtls}
[ -f "$MB/include/mbedtls/ssl.h" ] || { echo "need mbed TLS headers (MBEDTLS_DIR)"; exit 1; }
SET=$W/aap                                   # stands in for /mnt/hbdebug/aap
build() {  # build <tree> <out>
  mkdir -p "$W/inc.$2"
  sed "s|^#define AAP_DIR .*|#define AAP_DIR \"$SET\"|" "$1/src/common/aap_paths.h" > "$W/inc.$2/aap_paths.h"
  gcc -std=gnu99 -O0 -w -pthread -I"$W/inc.$2" -I"$1/src/libcicaa" -I"$1/src/common" -I"$MB/include" \
      '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>' -o "$W/$2" "$R/tools/open/test/sd_host_test.c" \
      -Wl,--unresolved-symbols=ignore-all
}
build "$OLD" old; build "$NEW" new
fails=0
run() {  # run <case name> <files...>  (name=content, content "-" = empty marker file)
  local name=$1; shift
  rm -rf "$SET"; mkdir -p "$SET"
  for f in "$@"; do printf '%s\n' "${f#*=}" > "$SET/${f%%=*}"; done
  # the plugin's layout decision (AAPlugin.cpp onConnect): Fullscreen = zoom.on && !wide.on && !video.txt
  local mh=0 dpi=0
  if [ -e "$SET/zoom.on" ] && [ ! -e "$SET/wide.on" ] && [ ! -e "$SET/video.txt" ]; then mh=210; dpi=120; fi
  "$W/old" $mh $dpi > "$W/o.txt"; "$W/new" $mh $dpi > "$W/n.txt"
  echo "== $name (files: $*; plugin layout $mh/$dpi)"
  grep -h "AA video margins" "$W/o.txt" | sed 's/^LOG /   old: /'
  grep -h "AA video margins" "$W/n.txt" | sed 's/^LOG /   new: /'
  grep -h "^VIDEO" "$W/o.txt" | sed 's/^/   old /'
  grep -h "^VIDEO" "$W/n.txt" | sed 's/^/   new /'
  python3 -I - "$W/o.txt" "$W/n.txt" "$name" <<'EOF' || fails=$((fails + 1))
import sys
def sd(path):
    h = [l.split()[1] for l in open(path) if l.startswith('SDHEX ')][0]
    return bytes.fromhex(h)
def var(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1; r |= (c & 0x7f) << s; s += 7
        if not c & 0x80: return r, i
def fields(body):                      # [(raw bytes of the whole field, field no, channel id or None)]
    out, i = [], 0
    while i < len(body):
        st = i; k, i = var(body, i)
        if k & 7 == 0: _, i = var(body, i); out.append((body[st:i], k >> 3, None)); continue
        n, i = var(body, i); v = body[i:i + n]; i += n
        cid = None
        if k >> 3 == 1 and v[:1] == b'\x08': cid, _ = var(v, 1)
        out.append((body[st:i], k >> 3, cid))
    return out
o, n, name = sd(sys.argv[1]), sd(sys.argv[2]), sys.argv[3]
assert o[:4] != b'' and o[4:6] == n[4:6] == b'\x00\x06', 'not an SD response'
fo, fn = fields(o[6:]), fields(n[6:])
extra = [f for f in fn if f[2] == 8]
rest = [f for f in fn if f[2] != 8]
nav = 'nav=on' in name
dn = 'daynight=' in name   # upstream-1218: daynight.txt day/night = channel 2 gets sensor NIGHT_DATA(10), rest identical
if dn:
    c2o = [f[0] for f in fo if f[2] == 2]; c2n = [f[0] for f in fn if f[2] == 2]
    ok = [f[0] for f in fo if f[2] != 2] == [f[0] for f in fn if f[2] != 2] and len(c2n) == 1 and \
         b'\x0a\x02\x08\x0a' in c2n[0] and b'\x0a\x02\x08\x0a' not in c2o[0] and len(c2n[0]) == len(c2o[0]) + 4
    print('   %s: SD body old %d, new %d bytes: only the sensor channel gained NIGHT_DATA(10): %s' % ('ok  ' if ok else 'FAIL', len(o) - 6, len(n) - 6, ok))
elif not nav:
    ok = o == n
    print('   %s: SD body %d bytes (as "AA tx SERVICE_DISCOVERY_RESPONSE n bytes"), old == new byte for byte: %s' % ('ok  ' if ok else 'FAIL', len(o) - 6, ok))
else:
    ok = len(extra) == 1 and [f[0] for f in rest] == [f[0] for f in fo]
    print('   %s: SD body old %d bytes, new %d bytes = old + 1 channel-8 descriptor (%s), all other fields identical: %s'
          % ('ok  ' if ok else 'FAIL', len(o) - 6, len(n) - 6, extra[0][0].hex() if extra else '-', ok))
sys.exit(0 if ok else 1)
EOF
}
# car logs 20261130g/k: media over USB (aaaudio.on), mic.txt on, no LOCATION sensor (gps.txt off): with these
# the SD body sizes equal the car's: 225 bytes (v4.6.2, wide.on) and 245 bytes (hudlog rc2 session = zoom.on + nav)
CAR=(aaaudio.on=- mic.txt=on gps.txt=off)
run "wide.on (car files today), no nav.txt"        "${CAR[@]}" wide.on=-
run "no screen file (Normal), no nav.txt"          "${CAR[@]}"
run "zoom.on (Fullscreen), no nav.txt"             "${CAR[@]}" zoom.on=-
run "wide.on, nav.txt off"                         "${CAR[@]}" wide.on=- nav.txt=off
run "wide.on, nav.txt default"                     "${CAR[@]}" wide.on=- nav.txt=default
run "wide.on, nav=on"                              "${CAR[@]}" wide.on=- nav.txt=on
run "zoom.on, nav=on"                              "${CAR[@]}" zoom.on=- nav.txt=on
run "wide.on, daynight.txt aa (= no file)"         "${CAR[@]}" wide.on=- daynight.txt=aa
run "wide.on, daynight=night"                      "${CAR[@]}" wide.on=- daynight.txt=night
run "wide.on, daynight=day"                        "${CAR[@]}" wide.on=- daynight.txt=day
[ $fails = 0 ] || { echo "SD COMPARE: $fails FAILED"; exit 1; }
echo "SD COMPARE OK (old $OLD, new $NEW)"
