#!/bin/bash
# v4.4A host tests (no car, no QNX): DSP recovery policy (recovery.h) + "phone frames pass through
# cicaalive unmodified" (passthrough_check.py).
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
# Negative controls run older versions of the code from the development history; in a tree without that history they are skipped.
has() { git -C "$R" cat-file -e "$1^{commit}" 2>/dev/null || { echo "SKIPPED negative control: no commit $1 in this history"; return 1; }; }
gcc -std=c99 -Wall -Wextra -Werror -I"$R/src/cicaalive" -o "$T/rec" "$R/tools/open/test/recovery_host_test.c"
"$T/rec"
gcc -std=c99 -Wall -Wextra -Werror -Wno-unused-function -I"$R/src/cicaalive" -o "$T/vtrim" "$R/tools/open/test/vtrim_host_test.c"
"$T/vtrim"                                                        # v4.6.1: video PTS trim
gcc -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -I"$R/src/cicaalive" -o "$T/sesslim" "$R/tools/open/test/sesslim_host_test.c"
bash "$R/tools/open/test/sesschange_host_test.sh"                 # v4.6.8: the same in the real player code, simulated DSP (~25 s)
"$T/sesslim"                                                      # v4.6.8: DSP session change before the frame limit + negative control
gcc -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -I"$R/src/cicaalive" -o "$T/alat" "$R/tools/open/test/alat_host_test.c"
"$T/alat"                                                         # v4.6.1: media audio latency policy + feeder model
python3 -I "$R/tools/open/test/input_path_check.py" "$R/src/libcicaa/aa_core.c"   # v4.6.1: iDrive input sent before every USB wait
python3 -I "$R/tools/open/test/passthrough_check.py" "$R/src/cicaalive/live.inc" "$R/src/cicaalive/cicaalive.c"
gcc -std=c99 -Wall -Wextra -Werror -Wno-unused-function -I"$R/src/libcicaa" -o "$T/ana" "$R/tools/open/test/anamorph_host_test.c"
"$T/ana"                                                          # v4.6.2: anamorph.txt/geom.txt rules + SPS size
bash "$R/tools/open/test/dspcls_host_test.sh"
gcc -std=c99 -Wall -Wextra -Werror -Wno-unused-function -I"$R/src/libcicaa" -o "$T/usbsel" "$R/tools/open/test/usbsel_host_test.c"
"$T/usbsel"                                                       # v4.6-net: phone found next to other USB devices
bash "$R/tools/open/test/aapnetd_host_test.sh"                    # v4.6-net
python3 -I "$R/tools/open/test/mic_cfg_host_test.py" "$R/src/plugin/AAPlugin.cpp"   # v4.6.2-mic: mic.txt route/hold/stop
python3 -I "$R/tools/open/test/mic_up_host_test.py" "$R/src/plugin/AAPlugin.cpp"    # mic-up1218: route=up 0x2E/0x58 + FABNavi gate
python3 -I "$R/tools/open/test/ptt_cic_host_test.py" "$R/src/plugin/AAPlugin.cpp"   # mic2: cic path notifies, never decodes twice
if has 5d03031; then
git -C "$R" show 5d03031:src/plugin/AAPlugin.cpp > "$T/mic2a.cpp"; cp "$R/src/plugin/iba_state.h" "$T/"    # negative controls: before review mic2 M1/K1
if python3 -I "$R/tools/open/test/ptt_cic_host_test.py" "$T/mic2a.cpp" > "$T/k1.txt" || ! grep -q 'BAD AA appears' "$T/k1.txt"; then echo "voice key test does not catch K1"; exit 1; fi
if python3 -I "$R/tools/open/test/mic_up_host_test.py" "$T/mic2a.cpp" > "$T/m1.txt" || ! tail -1 "$T/m1.txt" | grep -q 'FAIL.*left == 0x58'; then echo "mic up test does not catch M1"; exit 1; fi
fi; if has 60a74f0; then
git -C "$R" show 60a74f0:src/plugin/AAPlugin.cpp > "$T/mic2b.cpp"                                          # negative control: the screen waited for the microphone
if python3 -I "$R/tools/open/test/mic_up_host_test.py" "$T/mic2b.cpp" > "$T/m2.txt" || ! tail -1 "$T/m2.txt" | grep -q 'FAIL.*ms <= 750'; then echo "mic up test does not catch the screen waiting"; exit 1; fi
fi; if has 261f0f5; then
git -C "$R" show 261f0f5:src/plugin/AAPlugin.cpp > "$T/j1.cpp"                                            # negative control: review J2, a refused release was forgotten
if python3 -I "$R/tools/open/test/mic_up_host_test.py" "$T/j1.cpp" > "$T/m3.txt" || ! tail -1 "$T/m3.txt" | grep -q 'FAIL.*g_mr.st == MR_HELD && g_up.conn == 0x58 && g_gate == 0'; then echo "mic up test does not catch J2"; exit 1; fi
fi
bash "$R/tools/open/test/wipe_host_test.sh"                       # mic2: the wipe package deletes only the sample and part_*
python3 -I "$R/tools/open/test/hud_plugin_check.py" "$R/src/plugin/AAPlugin.cpp"  # hud-draw rc2: plugin HUD probe gated by hud.txt
python3 -I "$R/tools/open/test/hud_send_host_test.py" "$R"           # hud-send: areas, pictures, commands, priorities
PF=(); for L in ${FOCUS_LOGS:-}; do [ -f "$L" ] && PF+=("$L") || echo "SKIPPED focus replay: no $L"; done
python3 -I "$R/tools/open/test/page_focus_host_test.py" "$R/src/plugin/AAPlugin.cpp" "${PF[@]}"   # hudlive3: AA never over a popup, CIC keys leave
old_must_fail() {  # <commit> <expected BAD line>: negative control, the older plugin must fail the focus test
  has "$1" || return 0
  git -C "$R" show "$1:src/plugin/AAPlugin.cpp" > "$T/old.cpp"
  if python3 -I "$R/tools/open/test/page_focus_host_test.py" "$T/old.cpp" > "$T/pf.txt" || ! grep -q "$2" "$T/pf.txt"; then echo "page focus test does not catch $1"; exit 1; fi; }
old_must_fail 4ce7cd5 'BAD car sequence'                          # hudlive2, did it in the car
python3 -I "$R/tools/open/test/view_layer_host_test.py" "$R/src/plugin/AAPlugin.cpp"
if has 2bf2f0c; then git -C "$R" show 2bf2f0c:src/plugin/AAPlugin.cpp > "$T/hb.cpp"
if python3 -I "$R/tools/open/test/view_layer_host_test.py" "$T/hb.cpp" > "$T/vl.txt" || ! grep -q 'BAD view in front' "$T/vl.txt"; then echo "view layer test does not catch AA over the PDC view"; exit 1; fi; fi
old_must_fail 2bf2f0c 'BAD PDC 0 ms after Connect'                   # hudbg1: AA over the PDC view
old_must_fail 10d2251 'BAD   reverse off: nothing for 5 s'        # hudlive3
old_must_fail 261f0f5 'BAD application 3 for 600 ms at every AA start'   # review J1: endless "away, back"
hud_mutant() {  # <file> <text to remove> <expected FAIL>: negative control for the review's F2 conditions
  rm -rf "$T/m"; mkdir -p "$T/m"; cp -r "$R/src" "$T/m/"
  python3 -I - "$T/m/src/plugin/$1" "$2" <<'PY'
import sys
s = open(sys.argv[1]).read(); assert s.count(sys.argv[2]) == 1, sys.argv[2]; open(sys.argv[1], 'w').write(s.replace(sys.argv[2], ''))
PY
  if python3 -I "$R/tools/open/test/hud_send_host_test.py" "$T/m" > "$T/m.txt" 2>&1 || ! grep -q "FAIL.*$3" "$T/m.txt"; then echo "HUD test does not catch: $2"; exit 1; fi; }
hud_mutant hud_send.h 'else if (pic) { hud_draw(q, ar->a, f); hud_switch(q, ar->b, ar->a); }' 'picture 2'
hud_mutant AAPlugin.cpp 'if (hud_bmw() == 1) { hud_yield(); return; }' 'command after BMW started'
hud_mutant AAPlugin.cpp 'if ((unsigned long)(mono_ms() - g_hud_ack_ms) >= 2000UL) hud_failed();' 'not accepted: taken away'
hud_mutant AAPlugin.cpp ' g_hud_ack_clear = g_hud_ack = 0;' 'Connect: clear sent again'
hud_mutant AAPlugin.cpp 'if (g_hud_q.at == g_hud_q.one && i + g_hud_q.one_n > 14) break;' 'wrong pair'
echo "HUD NEGATIVE CONTROLS OK"
python3 -I "$R/tools/open/test/hud_bg_host_test.py" "$R"
bg_mutant() {  # <text> <replacement> <expected FAIL>
  python3 -I - "$R/src/plugin/AAPlugin.cpp" "$T/m/src/plugin/AAPlugin.cpp" "$1" "$2" <<'PY'
import sys
s = open(sys.argv[1]).read(); assert s.count(sys.argv[3]) == 1, sys.argv[3]; open(sys.argv[2], 'w').write(s.replace(sys.argv[3], sys.argv[4]))
PY
  cp "$R/src/plugin/hud_send.h" "$T/m/src/plugin/"
  if python3 -I "$R/tools/open/test/hud_bg_host_test.py" "$T/m" > "$T/m.txt" 2>&1 || ! grep -q "FAIL.*$3" "$T/m.txt"; then echo "HUD background test does not catch: $1"; cat "$T/m.txt"; exit 1; fi; }
bg_mutant '!g_tail_stop && g_hud_left && !g_hud_off' '!g_tail_stop && 0' 'ended: cleared'
bg_mutant 'if (hud_bmw() == 1) { hud_yield(); return; }' '' 'BMW started after command'
bg_mutant '(g_hud_left || g_aa_hud(v, d, u))' 'g_aa_hud(v, d, u)' 'then no more ticks'
bg_mutant ' && (unsigned long)(mono_ms() - g_tail_ms) < 120000UL' '' 'endless'
bg_mutant 'if (!wait) g_tail_stop = 1;' 'g_tail_stop = 1;' 'Connect ignored for 3 s'
bg_mutant 'dlsym(h, "pluginAppInfo") == (void*)&pluginAppInfo' 'dlsym(h, "pluginAppInfo") != 0' 'another copy: no bg'
echo "HUD BACKGROUND NEGATIVE CONTROLS OK"
python3 -I "$R/tools/open/test/ret_guard_host_test.py" "$R/src/plugin/AAPlugin.cpp" # upstream-1218: auto return never over PDC/camera
g++ -std=gnu++11 -Wall -Wextra -Werror -Wno-unused-variable -I"$R/src/plugin" -o "$T/ibatd" "$R/tools/open/test/iba_teardown_host_test.cpp"
"$T/ibatd"                                                         # upstream-1218: issue 31 teardown
bash "$R/tools/open/test/scripts_check.sh"                        # v4.6-net: sh -n of every CIC script
# hud-draw rc1: libcicaa vs the car's hudlog rc3 / v4.6.2-rc3 sources (need mbed TLS 3.6.7 headers: build_c.sh fetches them)
MB=${MBEDTLS_DIR:-$R/third_party/mbedtls}
if [ -f "$MB/include/mbedtls/ssl.h" ]; then
  mkdir -p "$T/hinc"; cp "$R/src/common/aap_paths.h" "$T/hinc/"
  gcc -std=gnu99 -O0 -w -pthread -I"$T/hinc" -I"$R/src/libcicaa" -I"$R/src/common" -I"$MB/include" '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>' \
      -o "$T/hudmap" "$R/tools/open/test/hud_map_host_test.c" -Wl,--unresolved-symbols=ignore-all
  "$T/hudmap"
  if has 7fa4249; then mkdir -p "$T/oldnav"; git -C "$R" show 7fa4249:src/libcicaa/aa_nav.h > "$T/oldnav/aa_nav.h"; cp --update=none "$R"/src/libcicaa/*.[ch] "$T/oldnav/"   # negative control: names were logged
  gcc -std=gnu99 -O0 -w -pthread -I"$T/hinc" -I"$T/oldnav" -I"$R/src/common" -I"$MB/include" '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>' \
      -o "$T/hudmap_old" "$R/tools/open/test/hud_map_host_test.c" -Wl,--unresolved-symbols=ignore-all
  if "$T/hudmap_old" > "$T/hm.txt" || ! grep -q 'street name in the log' "$T/hm.txt"; then echo "HUD map test does not catch street names in the log"; exit 1; fi; fi
  for L in ${HUD_LOGS:-}; do     # hud-live: real drives (not in git: addresses)
    if [ -f "$L" ]; then MBEDTLS_DIR=$MB python3 "$R/tools/open/test/hud_replay.py" "$R" "$L"; else echo "SKIPPED hud replay: no $L"; fi; done
  has e61-v4.6.2-rc3 && MBEDTLS_DIR=$MB bash "$R/tools/open/test/sd_compare.sh" | tail -1          # hudlog rc3: SD vs v4.6.2-rc3
  has e61-hudlog-rc3 && MBEDTLS_DIR=$MB bash "$R/tools/open/test/hud_compare.sh" | tail -1         # hud-draw: SD + logs vs hudlog rc3
else echo "SKIPPED hud/sd compare: no mbed TLS headers at $MB (run tools/open/build_c.sh first)"; exit 1; fi
echo "ALL HOST TESTS OK"
