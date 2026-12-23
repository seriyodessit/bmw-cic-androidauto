#!/usr/bin/env python3
"""mic-up1218 host test: the plugin's route=up connection state machine (AAPlugin.cpp: g_mr/g_up,
up_gate, mr_set, mic_route_ack, up_tick) is cut out of the source, compiled with gcc against stubs
and driven through car-like sequences. Main property: the FABNavi gate (libcicaa cicaa_voice_conn)
is never open unless 0x58 is ACKed and held, and it closes at least one tick before 0x58 is released.
usage: mic_up_host_test.py <AAPlugin.cpp>"""
import os, subprocess, sys, tempfile
src = open(sys.argv[1]).read()
def cut(a, b):
    i = src.index(a); return src[i:src.index(b, i)]
part = cut('enum { MR_IDLE, MR_REQ', 'typedef int (*MrConnection)') + cut('static void up_tick(', '/* auto_tick (HMI thread)')
# the wait line(s) of iba_do() itself
guard = cut('    if (op == IBA_RELEASE && ', '    int route = op == IBA_STOP')
stub = r'''
#include <stdio.h>
#include "iba_state.h"
static IbaState g_iba;
#include <stdlib.h>
#include <pthread.h>
enum { MRT_NONE = 0, MRT_OWN = 1, MRT_CIC = 2, MRT_AUTO = 3, MRT_UP = 4 };
typedef void (*fn_setint)(int); typedef int (*fn_int)(void);
static int g_mic_up = 1, g_logs = 1, g_mic_rt = MRT_UP, g_mic_rid = 0x31, g_mic_nofab = 0, g_live_disp = 1;
static volatile int g_mic_cic = 0, g_ptt_stopped = 0; static volatile long g_ptt_ms = 0;
static long g_now = 100000;
static long mono_ms(void) { return g_now; }
static void alog(const char* s) { printf("  log %s\n", s); }
static void alog_val(const char* s, int v) { printf("  log %s=%d\n", s, v); }
static unsigned put_str(char* b, unsigned n, const char* s) { while (*s) b[n++] = *s++; return n; }
static unsigned put_int(char* b, unsigned n, int v) { return n + (unsigned)sprintf(b + n, "%d", v); }
static int g_lvl = 0, g_gate = 0, g_routed = 0, g_issued_build = -1, g_issued_id = 0, g_nissue = 0;
static int lib_want(void) { return g_lvl; }
static int g_busy = 0; static int lib_busy(void) { return g_busy; }
static fn_int g_aa_voice_busy = lib_busy;
static void lib_gate(int on) { g_gate = on; }
static void lib_routed(int r) { g_routed = r; }
static fn_int g_aa_speech_want = lib_want; static fn_setint g_aa_voice_conn = lib_gate, g_aa_mic_routed = lib_routed;
static unsigned g_h = 0xf000;
static int mr_issue(int build, unsigned short id);
static int g_rc = 1;   /* rc of the native call */
'''
issue = r'''
static int mr_issue(int build, unsigned short id) {
    g_issued_build = build; g_issued_id = id; g_nissue++; g_mr.h = ++g_h;
    printf("  CIC %s 0x%02x (gate=%d)\n", build ? "build" : "release", id, g_gate);
    if (!build && id == 0x58 && g_gate) { printf("FAIL: 0x58 released with the FABNavi gate open\n"); exit(1); }
    return g_rc;
}
static int held58 = 0;
static void check(void) {
    if (g_gate && !(g_mr.st == MR_HELD && g_up.conn == 0x58)) { printf("FAIL: gate open while not holding 0x58 (st=%d conn=%x)\n", g_mr.st, g_up.conn); exit(1); }
}
static int g_stopping = 0;
static void tick(int n) { while (n--) { g_now += 250; up_tick(1, g_stopping, g_now, !g_stopping); check(); } }
static void ack(int ok) { mic_route_ack(g_issued_build, g_mr.h, ok, ok ? -1 : 66); check(); }
static int g_dsp_pid = 0, g_iba_layer = 0, g_iba_source_changed = 0;
@HELD@
static void stop_step(IbaOp op) {
@GUARD@
    g_iba.issue(op, 1, g_now);
}
/* display stop as auto_tick does it: mic first, then one native step; the CIC answers one tick later.
   Returns the ms from the stop request to DISCONNECT (screen given back); *end = ms until the player is idle, *c4 = ms until C4 is
   released (0 = not held), *left = connection still ours at the end. */
static long stop_display(int keep_audio, int held_ms, int helper_ms, int answers, int* left, long* end, long* c4) {
    g_iba = IbaState(); g_iba.ready = 1; g_iba_keep_audio = keep_audio; g_stopping = 0;
    static const IbaOp up[] = {IBA_AUDIO, IBA_CONNECT, IBA_START, IBA_SHOW, IBA_RELEASE};
    for (int i = 0; i < (keep_audio ? 4 : 5); ++i) { g_iba.issue(up[i], 1, g_now); g_iba.ack(up[i], 1, 1); }
    g_lvl = 2; tick(1); if (g_issued_id != 0x58 || g_mr.st != MR_REQ) { printf("FAIL: no 0x58 request\n"); exit(1); }
    ack(1); tick(held_ms / 250); g_busy = 1; g_stopping = 1; g_iba.stopping = 1;
    long t0 = g_now, ms = 0; *c4 = 0;
    for (int i = 0; i < 40; ++i) {
        if (g_now - t0 >= helper_ms) g_busy = 0;
        if (g_mr.st == MR_REL && answers) ack(1);
        for (int k = 1; k < 9; ++k) if (g_iba.sent[k] && !g_iba.result[k]) g_iba.ack((IbaOp)k, 1, 1);
        tick(1);
        IbaOp op = g_iba.next(); if (op < IBA_WAIT) stop_step(op);
        if (g_iba.sent[IBA_DISCONNECT] && !ms) ms = g_now - t0;
        if (keep_audio && g_iba.sent[IBA_RELEASE] && !*c4) *c4 = g_now - t0;
        if (g_iba.next() == IBA_DONE && !held()) break;                   /* the player goes idle */
    }
    *left = g_mr.st == MR_IDLE ? 0 : g_up.conn;
    *end = g_now - t0;
    printf("  %s, 0x58 held %d ms, helper %d ms, CIC %s: screen back after %ld ms, C4 %ld, idle %ld, left 0x%x\n", keep_audio ? "AA Audio" : "BT Audio",
           held_ms, helper_ms, answers ? "answers" : "silent", ms, *c4, *end, *left);
    g_busy = 0; g_stopping = 0; g_lvl = 0; if (g_mr.st == MR_REL) ack(1);
    for (int i = 0; i < 40 && g_mr.st != MR_IDLE; ++i) { tick(1); if (g_mr.st == MR_REL || g_mr.st == MR_C4) ack(1); }
    tick(8); if (g_mr.st == MR_C4) ack(1);
    return ms;
}
#define EXPECT(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) {
    puts("1. PTT START -> 0x2E at once (before the phone opens ch7), CIC refuses 3x -> given up, C4 again");
    g_ptt_ms = g_now; tick(1); EXPECT(g_issued_build == 1 && g_issued_id == 0x2e && g_mr.st == MR_REQ);
    ack(0); EXPECT(g_mr.st == MR_IDLE && g_up.tries == 1);
    tick(4); EXPECT(g_issued_id == 0x2e && g_mr.st == MR_REQ); ack(0);
    g_lvl = 1; tick(4); EXPECT(g_issued_id == 0x2e && g_mr.st == MR_REQ); ack(0);
    EXPECT(g_up.tries == 3);
    tick(1); EXPECT(g_issued_id == 0xc4 && g_mr.st == MR_C4);  /* given up -> C4 again at once */
    ack(1); EXPECT(g_mr.st == MR_IDLE);
    { int n = g_nissue; tick(8); EXPECT(g_nissue == n); }       /* no 4th try in this episode */
    puts("2. new episode: mic granted (routed=1), answer -> 0x2E released, 0x58 requested, gate only after its ACK");
    g_lvl = 0; tick(1); g_ptt_ms = 0; g_lvl = 1; tick(1); EXPECT(g_issued_id == 0x2e && g_mr.st == MR_REQ);
    ack(1); EXPECT(g_mr.st == MR_HELD && g_routed == 1 && g_gate == 0);
    g_lvl = 2; tick(1); EXPECT(g_issued_build == 0 && g_issued_id == 0x2e && g_mr.st == MR_REL);
    ack(1); EXPECT(g_mr.st == MR_RELDONE && g_routed == 0);
    tick(1); EXPECT(g_mr.st == MR_IDLE && g_mr.c4 == 1);        /* C4 deferred: a speech target is left */
    tick(1); EXPECT(g_issued_build == 1 && g_issued_id == 0x58 && g_mr.st == MR_REQ && g_gate == 0);
    tick(3); EXPECT(g_gate == 0);                               /* no ACK yet: FABNavi stays closed */
    ack(1); EXPECT(g_mr.st == MR_HELD && g_gate == 1);
    puts("3. answer over -> gate closes first, 0x58 released on the next tick, then C4 again");
    g_lvl = 0; tick(1); EXPECT(g_gate == 0 && g_mr.st == MR_HELD);
    tick(1); EXPECT(g_issued_build == 0 && g_issued_id == 0x58 && g_mr.st == MR_REL);
    ack(1); tick(1); tick(1); EXPECT(g_issued_id == 0xc4 && g_mr.st == MR_C4); ack(1);
    puts("4. 0x58 refused -> FABNavi never opens; no ACK at all -> released after 5 s");
    g_lvl = 2; tick(1); EXPECT(g_issued_id == 0x58); ack(0); EXPECT(g_gate == 0 && g_mr.st == MR_IDLE);
    tick(4); EXPECT(g_issued_id == 0x58 && g_mr.st == MR_REQ);
    tick(21); EXPECT(g_issued_build == 0 && g_issued_id == 0x58 && g_mr.st == MR_REL && g_gate == 0);
    puts("5. route=up-nofab: level 2 never becomes 0x58");
    g_lvl = 0; tick(25); EXPECT(g_issued_id == 0xc4 && g_mr.st == MR_C4); ack(1); EXPECT(g_mr.st == MR_IDLE);
    g_mic_nofab = 1; g_lvl = 2; tick(8); EXPECT(g_issued_id != 0x58 && g_gate == 0);   /* (libcicaa never says 2 with nofab) */
    g_lvl = 0; tick(30); if (g_mr.st == MR_C4) ack(1); tick(1); EXPECT(g_mr.st == MR_IDLE);
    puts("6. display not shown: no request even with level 1");
    g_mic_nofab = 0; g_lvl = 1; g_live_disp = 0; { int n = g_nissue; tick(8); EXPECT(g_nissue == n); }
    g_live_disp = 1; g_lvl = 0; tick(30); if (g_mr.st == MR_C4) ack(1); tick(1); EXPECT(g_mr.st == MR_IDLE);
    puts("7. review B1: helper still on FABNavi -> 0x58 kept until it closed (max 1 s)");
    g_lvl = 2; tick(1); EXPECT(g_issued_id == 0x58 && g_mr.st == MR_REQ); ack(1); EXPECT(g_gate == 1);
    g_busy = 1; g_lvl = 0; tick(1); EXPECT(g_gate == 0 && g_mr.st == MR_HELD);
    tick(2); EXPECT(g_mr.st == MR_HELD);                                  /* 0.5 s: still waiting */
    g_busy = 0; tick(1); EXPECT(g_issued_build == 0 && g_issued_id == 0x58 && g_mr.st == MR_REL);
    ack(1); tick(2); if (g_mr.st == MR_C4) ack(1); tick(1);
    g_lvl = 2; tick(1); ack(1); EXPECT(g_gate == 1);
    g_busy = 1; g_lvl = 0; tick(1); tick(4); EXPECT(g_mr.st == MR_REL && g_issued_id == 0x58);  /* 1 s timeout */
    g_busy = 0; ack(1); tick(2); if (g_mr.st == MR_C4) ack(1); tick(1); EXPECT(g_mr.st == MR_IDLE);
    puts("8. review S1: display stopping while 0x58 held -> gate closes, then 0x58 released");
    g_lvl = 2; tick(1); ack(1); EXPECT(g_gate == 1);
    g_stopping = 1; tick(1); EXPECT(g_gate == 0); tick(1); EXPECT(g_issued_build == 0 && g_issued_id == 0x58 && g_mr.st == MR_REL);
    ack(1); g_stopping = 0; g_lvl = 0; tick(2); if (g_mr.st == MR_C4) ack(1); tick(2); if (g_mr.st == MR_C4) ack(1); EXPECT(g_mr.st == MR_IDLE);
    puts("9. display stop: the screen never waits for the 0x58 release; that ends in the background, at most 3 s, in both audio modes");
    for (int aa = 0; aa < 2; ++aa) for (int h = 500; h <= 10500; h += 10000) for (int b = 0; b <= 5000; b += 2500) {
        int left; long end, c4, ms = stop_display(aa, h, b, 1, &left, &end, &c4);
        EXPECT(ms <= 750); EXPECT(!left && end <= 2250);
        if (aa) EXPECT(c4 && c4 >= (b > 1000 ? 1000 : b));                                      /* C4 after 0x58 */
        ms = stop_display(aa, h, b, 0, &left, &end, &c4); EXPECT(ms <= 750); EXPECT(left == 0x58 && end >= 3000 && end <= 4000 && c4 <= 3750);   /* no answer: given up */
    }
    puts("11. review J2: a release refused or not sent stays held, is sent again 1 s later, 3 tries; the stopping player waits for it");
    { g_lvl = 2; tick(1); ack(1); EXPECT(g_gate == 1);
      g_lvl = 0; tick(1); tick(1); EXPECT(g_issued_build == 0 && g_mr.st == MR_REL); int n = g_nissue;
      ack(0); EXPECT(g_mr.st == MR_HELD && g_up.conn == 0x58 && g_gate == 0);       /* refused: still ours */
      tick(3); EXPECT(g_nissue == n); tick(1); EXPECT(g_nissue == n + 1 && g_mr.st == MR_REL);
      ack(1); tick(2); if (g_mr.st == MR_C4) ack(1); tick(1); EXPECT(g_mr.st == MR_IDLE && g_up.conn == 0); }
    { g_lvl = 2; tick(1); ack(1); EXPECT(g_gate == 1);
      g_rc = 0; g_lvl = 0; g_iba = IbaState(); g_iba.stopping = 1; g_iba.issued_at[IBA_STOP] = g_now - 5000;
      tick(1); EXPECT(g_gate == 0); int n = g_nissue;
      tick(1); EXPECT(g_nissue == n + 1 && g_mr.st == MR_HELD && g_up.conn == 0x58);   /* not sent: still held */
      EXPECT(mic_up_stop_wait());                                                      /* past the 3 s, but a retry is due */
      tick(3); EXPECT(g_nissue == n + 1); tick(1); EXPECT(g_nissue == n + 2 && g_mr.st == MR_HELD);
      g_rc = 1; tick(4); EXPECT(g_nissue == n + 3 && g_mr.st == MR_REL && mic_up_stop_wait());
      ack(0); EXPECT(g_mr.st == MR_HELD && g_up.conn == 0x58);
      tick(8); EXPECT(g_nissue == n + 3 && !mic_up_stop_wait()); }                     /* 3 tries, then given up: logged, still held */
    puts("10. nothing held, or another route: no wait");
    g_iba = IbaState(); g_iba.issued_at[IBA_STOP] = g_now; EXPECT(!mic_up_stop_wait());
    g_iba.stopping = 1; g_mic_up = 0; g_mic_rt = MRT_OWN; g_mr.st = MR_HELD; EXPECT(!mic_up_stop_wait());
    puts("MIC UP HOST TEST: OK"); return 0;
}
'''
d = tempfile.mkdtemp()
if 'static int mic_up_stop_wait() {' not in src: part += 'static int mic_up_stop_wait() { return 0; }\n'      # negative control: old source
open(os.path.join(d, 't.cpp'), 'w').write(stub + part + issue.replace('@GUARD@', guard).replace('@HELD@', 'static ' + cut('bool held() {', '\n')))
subprocess.check_call(['g++', '-std=gnu++11', '-I', os.path.dirname(os.path.abspath(sys.argv[1])), '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Werror', '-o', os.path.join(d, 't'), os.path.join(d, 't.cpp')])
rc = subprocess.call([os.path.join(d, 't')], stdout=open(os.path.join(d, 'out.txt'), 'w'))
out = open(os.path.join(d, 'out.txt')).read()
print('\n'.join(l for l in out.splitlines() if not l.startswith('  log')))
sys.exit(rc)
