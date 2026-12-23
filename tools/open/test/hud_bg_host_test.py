#!/usr/bin/env python3
"""hudbg1 host test: guidance on the HUD while AA is in the background (hud.txt "on send bg").
hud_send_cfg(), hud_bg_post(), hud_bg_pinned() and the poll thread's wait and end are cut out of AAPlugin.cpp and run with the
real hud_send_tick() and the terminal model of hud_send_host_test.py. usage: hud_bg_host_test.py <repo>"""
import os, subprocess, sys, tempfile
R = sys.argv[1]; HERE = os.path.dirname(os.path.abspath(__file__))
sys.argv = ['x', R]
ns = {'__name__': 'model', '__file__': HERE + '/hud_send_host_test.py'}
exec(compile(open(HERE + '/hud_send_host_test.py').read(), 'hud_send_host_test.py', 'exec'), ns)
src = ns['src']; cut = ns['cut']
def fn(a): i = src.index(a); return src[i:src.index('\n}\n', i) + 3]
conn = cut('    if (g_poll_alive) {             /* "bg" only', '    if (auto_busy_control() || g_iba.owns')
wait = cut('        if (!g_hud_bg) sleep(1);', '        if (g_poll_quit) break;')
tail = cut('    int bg = g_hud_bg;', '    g_poll_alive = 0;')
assert src.index('g_hud_send = hud_send_cfg();') < src.index('if (g_hud_bg && !hud_bg_pinned()) g_hud_bg = 0;\n    int rc = g_aa_start();')
assert '    g_poll_alive = 0;   /* review: before g_aa_polling, so a new Connect never sees it cleared late */\n    if (!bg) g_aa_polling = 0;' in src
assert 'if (g_iba_hud_only) hud_send_tick(1); else auto_tick(g_app);' in src
code = ns['test'].replace('@CUT@', ns['part']).replace('@STATE@', ns['state'])
code = code[:code.index('#define CONNECT()')].rstrip()
code = code[:code.rindex('\n')] if code.endswith('int main() {') else code
code = code.replace('static void alog(const char* s) { printf("  log %s\\n", s); }', 'static void alog(const char*) {}') + r'''
#include <time.h>
#define nanosleep(t, r) step()
#define AAP_DIR "@DIR@"
#define AAP_PLUGIN_SO "x"
#include <fcntl.h>
#include <unistd.h>
static int hud_txt_on() { return 1; }
static int g_hud_bg = 0, g_auto_worker = 0, g_auto_abort = 0, g_auto_shutdown = 0, g_auto_mtx[1], g_iba_queue_ready = 1, g_hmi_tid = 1, g_opened = 0;
static volatile int g_poll_quit = 0, g_tail_stop = 0, g_aa_polling = 1, g_poll_alive = 1; static volatile long g_tail_ms = 0;
#define MODEL_STATUS 0
static void ui(int, int, const char*) {}
static void lockm(int*) {} 
#define pthread_mutex_lock lockm
#define pthread_mutex_unlock lockm
static void* g_sym = 0; static void* g_handle = (void*)1;
#define dlopen(p, f) (++g_opened, g_handle)
#define dlsym(h, n) (h ? g_sym : 0)
static void alog_val(const char*, int) {}
static int pending = 0, posts = 0, hmi_dead = 0; static int auto_pending() { return pending; }
static int iba_queue(int only) { CHECK(only == 1, "not a HUD-only tick"); if (pending) return 0; ++posts; pending = 1; return 1; }
static int steps = 0; static void (*on_step)() = 0;
/* 250 ms pass, then the HMI thread runs what is queued (tick() moves the clock) */
static int step() { ++steps; if (on_step) on_step(); if (pending && !hmi_dead) { pending = 0; tick(1, 1); } else g_now += 250; CHECK(steps < 100000, "endless"); if (steps >= 100000) exit(1); return 0; }
static void sleep1(int) { step(); step(); step(); step(); }
#define sleep sleep1
struct CicPluginAppInfo { int x; }; static CicPluginAppInfo pluginAppInfo;
@FN@
static void second() { do { 
@WAIT@
 } while (0); }
static void seconds(int n) { while (n--) second(); }
static void ended() { g_have = 0; g_poll_alive = 1; g_aa_polling = 1;
@TAIL@
    g_poll_alive = 0; g_aa_polling = 0; }
static bool connect(int app = 0) {
@CONN@
    return false; }
static int cfg(const char* s) { FILE* f = fopen(AAP_DIR "/hud.txt", "w"); fputs(s, f); fclose(f); return hud_send_cfg() * 10 + g_hud_bg; }
static void fresh() { g_hud_off = g_hud_tested = g_hud_fail = 0; g_hud_refused = 0; g_hud_why = -1; g_deaf = g_fail = 0; g_conn = 1; g_bmw_at = -1; on_step = 0; g_tail_stop = g_poll_quit = 0; hmi_dead = pending = 0; g_auto_worker = 0; rg(1, 0); set(HP_TURN, 1, 0, 0, "260", "m"); }
static int n0; static void hear() { if (steps == n0 + 60) g_deaf = 0; }
static void press() { if (steps == n0 + 6 || steps == n0 + 11 || steps == n0 + 14) CHECK(connect(), "Connect starts AA over a pending clear"); }
static void press1() { if (steps == n0 + 1) connect(); }
static void quit() { if (steps == n0 + 6) g_poll_quit = 1; }
int main() {
    CHECK(cfg("on send") == 10 && cfg("on send bg") == 11 && cfg("on send bg fg=any\n") == 11 && cfg("on bg send") == 11 && cfg("on send bgx") == 10 && cfg("test send bg") == 30 && cfg("on") == 0, "hud.txt words");
    g_hud_ar.frame = 1; g_hud_ar.road = 2; g_hud_ar.dist = 3; g_hud_ar.a = 4; g_hud_ar.b = 5; g_hud_ar_ok = 1; tip[4] = tip[5] = -1; g_aa_hud = lib;
    fresh(); g_hud_send = 1; g_hud_bg = 0; seconds(20); CHECK(!posts && !g_sent, "without bg: no tick");
    g_hud_bg = 1; g_hud_send = 2; seconds(5); CHECK(!posts, "only with send"); g_hud_send = 1;
    g_have = 0; seconds(20); CHECK(!posts, "no route: no tick"); g_have = 1;
    g_auto_worker = 1; seconds(5); CHECK(!posts, "display worker posts itself"); g_auto_worker = 0; g_auto_abort = 1; seconds(5); CHECK(!posts, "CIC hangs: no tick"); g_auto_abort = 0;
    /* menu or radio on the screen */
    seconds(6); CHECK(vis[1] && vis[4] && !strcmp(text[3], "260 m"), "shown in the background");
    set(HP_ROUND, 0, 3, 270, "80", "m"); seconds(2); CHECK(!strcmp(text[3], "80 m") && !strcmp(text[2], "3") && vis[4] && !polys[5], "new manoeuvre within 2 s");
    g_have = 0; seconds(1); CHECK(blank(), "route ends in the background"); seconds(1); { int p = posts; seconds(10); CHECK(posts == p && !g_hud_left, "then no more ticks"); }
    /* BMW route started from the menu with ours on the HUD, after every single command of a redraw */
    for (int n = 1; n < 60; ++n) { fresh(); seconds(6); CHECK(vis[1], "shown"); set(HP_SHARP, 0, 0, 0, "50", "m"); int b = g_sent; g_bmw_at = n; seconds(3); if (g_bmw_at > 0) { CHECK(n > 10, "few"); break; }
        g_have = 0; seconds(5); ended(); CHECK(g_sent == b + n && !g_hud_left, "BMW started after command %d", n); CHECK(!g_aa_polling, "ended"); }
    fresh(); seconds(6); rg(1, 1); { int b = g_sent; seconds(10); CHECK(g_sent == b, "BMW guides: silent"); rg(1, 0); seconds(2); CHECK(g_sent == b, "3 s after BMW"); seconds(3); CHECK(vis[1] && g_sent > b, "ours again"); }
    /* AA over (unplugged): until the clear is accepted */
    fresh(); seconds(6); CHECK(vis[1], "shown"); n0 = steps; ended(); CHECK(blank() && !g_hud_left && steps - n0 <= 4, "ended: cleared after %d steps", steps - n0);
    fresh(); seconds(6); g_deaf = 1; n0 = steps; on_step = hear; ended(); CHECK(blank() && !g_hud_left && steps - n0 > 60 && steps - n0 < 90, "HUD deaf for 15 s: accepted after %d steps", steps - n0);
    fresh(); seconds(6); g_deaf = 1; n0 = steps; ended(); CHECK(g_hud_off && steps - n0 < 600, "deaf for ever: given up after %d steps", steps - n0); g_deaf = 0;
    fresh(); seconds(6); g_conn = 0; n0 = steps; on_step = press; ended(); CHECK(steps - n0 >= 14 && steps - n0 <= 15 && g_hud_left, "Connect ignored for 3 s, then stops: %d steps", steps - n0); g_conn = 1; CHECK(!connect(), "next Connect starts AA");
    fresh(); seconds(6); CHECK(vis[1], "shown"); n0 = steps; on_step = press1; ended(); CHECK(blank() && !g_hud_left, "Connect at once: still cleared");
    fresh(); seconds(6); g_conn = 0; n0 = steps; ended(); CHECK(g_hud_left && steps - n0 == 480, "never connected: ends after 2 min, not %d steps", steps - n0); g_conn = 1;
    fresh(); seconds(6); g_hud_ar_ok = 0; n0 = steps; ended(); CHECK(steps - n0 == 480, "areas not read: ends after 2 min, not %d steps", steps - n0); g_hud_ar_ok = 1;
    fresh(); seconds(6); g_conn = 0; n0 = steps; on_step = quit; ended(); CHECK(steps - n0 <= 7, "unload: stops"); g_conn = 1;
    fresh(); seconds(6); CHECK(vis[1], "leftover replaced after the next Connect");
    /* kept loaded: only if the loader gives this very copy, asked once (a template: one static per case) */
    g_sym = &pluginAppInfo; CHECK(hud_bg_pinned<0>() && hud_bg_pinned<0>() && g_opened == 1, "own copy, opened once");
    g_sym = &g_opened; CHECK(!hud_bg_pinned<1>(), "another copy: no bg"); g_sym = 0; CHECK(!hud_bg_pinned<2>(), "no symbol: no bg");
    g_handle = 0; g_sym = &pluginAppInfo; CHECK(!hud_bg_pinned<3>(), "not opened: no bg");
    if (g_bad) { printf("HUD BACKGROUND: %d FAILED\n", g_bad); return 1; }
    printf("HUD BACKGROUND OK (%d ticks, %d commands)\n", posts, g_sent); return 0;
}
'''
with tempfile.TemporaryDirectory() as t:
    code = code.replace('@DIR@', t).replace('@FN@', fn('static int hud_send_cfg() {') + fn('static void hud_bg_post() {') + fn('static int hud_bg_pinned() {').replace('static int hud_bg_pinned', 'template <int CASE> static int hud_bg_pinned')).replace('@WAIT@', wait).replace('@TAIL@', tail).replace('@CONN@', conn)
    open(t + '/t.cpp', 'w').write(code)
    subprocess.check_call(['g++', '-std=gnu++11', '-Wall', '-Wextra', '-Wno-unused', '-fsanitize=address,undefined', '-fno-sanitize=alignment', '-I' + R + '/src/plugin', '-o', t + '/t', t + '/t.cpp'])
    sys.exit(subprocess.call([t + '/t']))
