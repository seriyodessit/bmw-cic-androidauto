#!/usr/bin/env python3
"""mic2 host test: ptt_seen() + ptt_hook() are cut out of AAPlugin.cpp and fed messages that are streams (a
second decode gets nothing, as in the car) for 3 proxies. Every CIC listener must see a START press and its
release (cic path), none a STOP press or any press on the own/up routes; AA not shown = the CIC handler.
A press the CIC got before AA took the input must be followed by its release (review mic2 K1).
usage: ptt_cic_host_test.py <AAPlugin.cpp>"""
import os, subprocess, sys, tempfile
src = open(sys.argv[1]).read()
def cut(a): i = src.index(a); return src[i:src.index('\n}\n', i) + 3]
code = r'''
#include <stdio.h>
enum { CICAA_IN_KEY = 1 };
typedef int (*MsgHandler)(void*, void*); typedef int (*ZGetI)(void*, int*);
typedef int (*PttValid)(void*, int); typedef int (*PttDecode)(void*, void*, int);
struct Msg { char pad[8]; unsigned char type; int v, read; };
union Proxy { char b[160]; int w[40]; };
static int heard[3][2]; static Proxy px[3];
static int kPttValid_(void*, int) { return 1; }
static int kPttDecode_(void* m, void* to, int) { Msg* s = (Msg*)m; if (s->read) return 0; s->read = 1; *(int*)to = s->v; return 1; }
static int kPttGetter_(void* p, int* v) { *v = ((Proxy*)p)->w[31]; return 1; }
static int (*kPttValid)(void*, int) = kPttValid_; static int (*kPttDecode)(void*, void*, int) = kPttDecode_; static int (*kPttGetter)(void*, int*) = kPttGetter_;
static void zbe_push_notify(void* p) { heard[(Proxy*)p - px][((Proxy*)p)->w[31] != 0]++; }
static int orig_handler(void* p, void* m) { if (!kPttDecode_(m, p ? ((Proxy*)p)->b + 124 : 0, 3)) return 0; zbe_push_notify(p); return 1; }
static struct { unsigned long* slot; unsigned long orig; } g_ptt = {0, (unsigned long)orig_handler};
static int shown = 1, voice = 0, keys[2], g_mic_on = 1, g_mic_stopkey = 4; static long now = 1000;
static int yes() { return 1; } static int aa_voice() { return voice; } static int aa_input_mode() { return shown; }
static void input(int, int c, int d) { if (d) keys[c == 84]++; }
static int (*g_aa_busy)() = yes, (*g_aa_voice)() = aa_voice; static void (*g_aa_input)(int, int, int) = input;
static long mono_ms() { return now; } static void alog(const char*) {} static void alog_val(const char*, int) {}
static volatile int g_mic_cic = 1, g_ptt_last = 0, g_ptt_stopped = 0, g_ptt_cic_voice = 0; static volatile long g_ptt_ms = 0; static int g_ptt_cic_press = 0;
@CUT@
static int bad = 0;
static void key(const char* what, int press, int release, int start, int stop) {   /* one press + release, each to all 3 proxies */
    int rc = 1; keys[0] = keys[1] = 0;
    for (int i = 0; i < 3; ++i) heard[i][0] = heard[i][1] = 0;
    for (int v = 1; v >= 0; --v) for (int i = 0; i < 3; ++i) { Msg m = {{0}, 12, v, 0}; now += 2; rc &= ptt_hook(&px[i], &m); }
    int ok = rc && keys[1] == start && keys[0] == stop;
    for (int i = 0; i < 3; ++i) ok &= heard[i][1] == press && heard[i][0] == release;
    printf("%s %s: CIC press %d%d%d release %d%d%d, AA start %d stop %d, rc %d\n", ok ? "ok " : "BAD", what, heard[0][1], heard[1][1], heard[2][1],
           heard[0][0], heard[1][0], heard[2][0], keys[1], keys[0], rc);
    bad += !ok;
}
/* AA takes (from_aa 0) or loses (1) the input after n of the 6 messages of one press */
static void change(const char* what, int from_aa, int n) {
    int rc = 1; keys[0] = keys[1] = 0; shown = from_aa;
    for (int i = 0; i < 3; ++i) heard[i][0] = heard[i][1] = 0;
    for (int m = 0; m < 6; ++m) { if (m == n) shown = !from_aa; Msg s = {{0}, 12, m < 3, 0}; now += 2; rc &= ptt_hook(&px[m % 3], &s); }
    int ok = rc && keys[1] == from_aa && !keys[0];
    for (int i = 0; i < 3; ++i) ok &= heard[i][1] <= heard[i][0] && heard[i][1] == !from_aa;   /* no press without a release */
    printf("%s %s after message %d: CIC press %d%d%d release %d%d%d, AA start %d\n", ok ? "ok " : "BAD", what, n, heard[0][1], heard[1][1],
           heard[2][1], heard[0][0], heard[1][0], heard[2][0], keys[1]);
    bad += !ok; shown = 1;
}
int main() {
    key("cic path, START", 1, 1, 1, 0);
    voice = 1; key("cic path, STOP", 0, 0, 0, 1);
    voice = 0; key("cic path, START again", 1, 1, 1, 0);
    shown = 0; key("AA not shown", 1, 1, 0, 0);
    shown = 1; g_mic_cic = 0; key("own/up route", 0, 0, 1, 0);
    for (int n = 1; n < 6; ++n) change("AA appears", 0, n);
    key("own/up route, next press", 0, 0, 1, 0);
    for (int n = 3; n < 6; ++n) change("AA leaves", 1, n);
    key("own/up route, next press", 0, 0, 1, 0);
    printf("PTT CIC PATH HOST TEST: %s\n", bad ? "FAILED" : "OK"); return bad != 0;
}
'''
part = (cut('static int ptt_seen(') + cut('static int ptt_hook('))
with tempfile.TemporaryDirectory() as d:
    c, x = os.path.join(d, 't.cpp'), os.path.join(d, 't')
    open(c, 'w').write(code.replace('@CUT@', part))
    subprocess.check_call(['g++', '-std=gnu++11', '-Wall', '-Wextra', '-Werror', '-o', x, c])
    sys.exit(subprocess.call([x]))
