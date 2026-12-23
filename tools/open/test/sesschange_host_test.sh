#!/bin/bash
# v4.6.8: planned DSP session change in the real player code (see sesschange_host_test.c)
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir "$T/src" "$T/aap"
cp "$R"/src/cicaalive/* "$R"/src/libcicaa/*.h "$R/src/common/aap_paths.h" "$T/src/"
sed -i "s#/mnt/hbdebug/aap#$T/aap#; s#/dev/shmem#$T#" "$T/src/aap_paths.h" "$T/src/live.inc"
truncate -s 2026684 "$T/aap/dvd_dm642_aa.bin"      # size = E61 DSP image
gcc -std=gnu99 -O2 -w -pthread "-DTDIR=\"$T\"" -I"$T/src" -o "$T/t" "$R/tools/open/test/sesschange_host_test.c"
run() { rm -f "$T"/ring_? "$T"/aap.* "$T/log"; "$T/t" "$@" || { grep -v "STAT\|V4 VID\|LAT\|PKT\|PAD" "$T/log" | tail -40; exit 1; }; }
#   name    vsess s    music quiet_from quiet_ms stop
run music   -     5400 1 0    0    0
run silence -     1700 1 1500 1500 0
run nomusic -     3200 0 0    0    0
run test90  90    2700 1 0    0    0
run stop    60    300  1 0    0    1
run off     off   2300 1 0    0    0
echo "SESSION CHANGE HOST TEST OK"
