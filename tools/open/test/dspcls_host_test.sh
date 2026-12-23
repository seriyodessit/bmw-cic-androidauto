#!/bin/bash
# v4.5.2 host test: the DSP text classifier of cicaalive.c (dspdbg.txt) at a flood of 400 msgs/s
# writes at most 8 DSPT lines + 1 DSPM line per second (40 lines/s log cap), classifies the
# real message formats of the car's DSP, and every IDR request in the tree carries a reason.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 -I - "$R" "$T" <<'PY'
import sys; R, T = sys.argv[1:3]
s = open(R + '/src/cicaalive/cicaalive.c').read()
a = s.index('/* ---------------- v4.5.2: classified DSP text'); b = s.index('static void mq_drain(void)')
pre = r'''#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
static int g_dbg_keep = 1; static volatile unsigned mq_lost; static uint64_t g_now;
static uint64_t now_us(void) { return g_now; }
static unsigned lines, dspt, dspm; static char last[400];
static void lg(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(last, sizeof last, f, a); va_end(a); lines++;
  if (!strncmp(last, "DSPT", 4)) dspt++;
  if (!strncmp(last, "DSPM", 4)) { dspm++; puts(last); } }
'''
main = r'''
int main(void) {
  static const char *m[] = {"003:008.086:(035%)(0/000%/003%) CreateDecoder: Decoder Library Version: CAL_Dec_C64x",
    "vdecRun: Show Vid Late 0.3 flds(15),ref=1,v=2,frm=3", "(060%) vesWaitForInputData: Waiting for complete frame (120 bytes received)",
    "vdecRun: Stream error AssembleDataToDecode=-7", "avSync: avSync:Clk Start Video at 0 (video=0, audio=0) StartRefClk",
    "tskVideoDecode: State RUNNING -> ENDOFSTREAM", "x Decoder detected EOS", "totally unknown text"};
  unsigned sec, i, worst = 0;
  for (sec = 0; sec < 5; sec++) {
    unsigned before = lines;
    for (i = 0; i < 400; i++) { g_now = sec * 1000000ull + i * 2500ull; dsp_cls(m[i % 8]); if (i % 20 == 0) dsp_cls_tick(); }
    g_now = (sec + 1) * 1000000ull; dsp_cls_tick();
    if (lines - before > worst) worst = lines - before;
  }
  printf("worst lines in one second: %u (DSPT %u, DSPM %u in 5 s)\n", worst, dspt, dspm);
  if (worst > 10) return 1;
  if (!strstr(last, "showlate=") || !strstr(last, "streamerr=") || !strstr(last, "clkstart=") || !strstr(last, "vstate=") || !strstr(last, "eos=") || !strstr(last, "other=")) return 2;
  if (!strstr(last, "load max 60%")) return 3;
  puts("DSPCLS HOST TEST OK"); return 0; }
'''
open(T + '/t.c', 'w').write(pre + s[a:b] + main)
PY
gcc -std=c99 -Wall -Werror -Wno-unused-function -o "$T/t" "$T/t.c"
"$T/t"
if grep -rnE 'want_idr *= *1\b' "$R/src"; then echo "IDR request without reason"; exit 1; fi
echo "IDR REASONS OK"
