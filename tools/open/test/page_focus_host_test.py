#!/usr/bin/env python3
"""hudlive3 host test: page focus and leaving AA (car log 22.12, 1512..1632: AA stayed over a popup, CIC keys did nothing).
page_focus(), leave_reason(), page_back(), key_leave(), ret_check(), leave_aa(), zbe_rev() and the start/stop part of the poll thread
are cut out of AAPlugin.cpp and run on a small model of the display (on 1.3 s after a start, off 0.3 s after a stop).
  page_focus_host_test.py <AAPlugin.cpp> [plugin.log ...]
With logs: every session's focus, key, gear and Connect lines are fed in again; the display must be on when it was on in the car,
except where the page had no focus. Differences are printed."""
import os, re, subprocess, sys, tempfile
src = open(sys.argv[1]).read()
def cut(a, b='\n}\n'):
    i = src.index(a); return src[i:src.index(b, i) + len(b)]
def opt(a): return cut(a) if a in src else ''
poll = src[src.index('        int proj = g_aa_proj ? g_aa_proj() : 1;'):src.index('        if (!g_aa_busy()) break;')]
code = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
namespace bmw { struct Parcel { int v; }; }
enum { PAGE_MAIN = 10, EVENT_MAIN = 206 };
@ENUM@
static long g_now; static long mono_ms() { return g_now; }
static int say = 0; static char last[200];
static void alog(const char* s) { snprintf(last, sizeof last, "%s", s); if (say) printf("  [%08.3f] %s\n", g_now / 1000.0, s); }
static void alog_val(const char* s, int v) { char b[200]; snprintf(b, sizeof b, "%s=%d", s, v); alog(b); }
static int parcel_bytes(const bmw::Parcel& p, unsigned char* b, int) { b[0] = p.v ? 255 : 0; return 1; }
static int parcel_bool(const unsigned char* b, int) { return b[0] != 0; }
static void parcel_log(const char* s, int, const unsigned char* b, int) { alog_val(s, b[0]); }
static volatile int g_page_app = -1;
static int g_app_now = 6; static int active_app() { return g_app_now; }
static int g_pj = 1; static int pj() { return g_pj; } static int (*g_aa_proj)() = pj;
static int g_trig = 0; static void trigger_main(const char* s) { ++g_trig; alog(s); }
static void zbe_release() {}
static volatile int g_e61 = 1, g_live_disp = 0, g_live_user = 0, g_aa_polling = 0, g_focus_left = 0, g_reverse = 0, g_tui_opened = 0,
    g_zbe_push_ok = 1, g_zbe_press_key = -1, g_zbe_held = 0, g_ret = RET_NONE, g_ret_tries = 0, g_aa_app = -1, g_ret_app = -1, g_page_focus = -1, g_page_wait = 0, g_start_direct = 0;
static volatile long g_btn_lost_ms = 0, g_bounce_ms = 0, g_zbe_press_ms = 0, g_zbe_rot_ms = 0, g_zbe_held_ms = 0, g_reverse_ms = 0, g_ret_loss_ms = 0, g_ret_next_ms = 0;
static long g_live_disp_ms = 0, g_bounce_hist[3], g_view_ret_ms[3]; static int g_aa_app_seen = -1, g_ret_same = 0, g_ret_app_log = -2;
/* display worker: busy from the request to the end, a start is dropped while busy */
static long on_at = 0, off_at = 0; static int g_video = 1, g_cic = 0;   /* g_cic, replay: 1 = HMI busy, start waits; 2 = CIC refuses the start */
static int live_video_ready() { return g_video; }
static int auto_busy_control() { return on_at || off_at || g_live_disp; }
static void auto_request(int c) { if (c == 1) { if (!auto_busy_control() && g_cic != 2) on_at = g_now + 1300; } else { if (on_at || g_live_disp) { on_at = 0; off_at = g_now + 300; } } }
typedef int (*ZHandler)(void*, void*); static int orig(void*, void*) { return 1; } enum { ZH_REV, ZG_GEAR }; static struct { void* orig; } g_zh[1] = {{(void*)orig}};
static int gear = 0; static int zget(int, void*, int* v) { *v = gear; return 1; }
@CUT@
static int live_req = 0, start_tries = 0; static long start_ms = 0;
static void poll() { if (!g_aa_polling) return; ret_check();
@POLL@
}
static long next_poll = 0, next_tick = 0; static int covered = 0;   /* covered: ms AA was over another application or in reverse */
static void upto(long t) {                                  /* 10 ms steps: display, poll once a second */
    while (g_now + 10 <= t) {
        g_now += 10;
        if (on_at && g_cic) { if (g_cic == 2) on_at = 0; else on_at = g_now + 1300; }
        if (on_at && g_now >= on_at) { on_at = 0; g_live_disp = 1; g_live_disp_ms = g_now; if (say) puts("  -- AA on"); }
        if (off_at && g_now >= off_at) { off_at = 0; g_live_disp = 0; if (say) puts("  -- AA off"); }
        if (g_now >= next_tick) {                           /* auto_tick, only while the display worker runs */
            next_tick = g_now + 250;
            if ((on_at || g_live_disp) && view_guard()) { if (say) puts("  -- AA hidden (view guard)"); on_at = 0; g_live_disp = 0; off_at = g_now + 300; }
        }
        if (g_live_disp && (g_reverse || (g_app_now >= 0 && g_app_now != 6))) covered += 10;
        if (g_now >= next_poll) { next_poll = g_now + 1000; poll(); }
    }
    if (t > g_now) g_now = t;
}
static void focus(int v) { bmw::Parcel p = {v}; page_focus(p); }
static void key(int k, int consumed) { g_zbe_press_key = k; g_zbe_press_ms = g_now; if (!consumed) key_leave(k); }
static void session() { page_app_learn(); g_aa_polling = 1; g_live_user = 1; g_focus_left = 0; g_ret = RET_NONE; g_bounce_ms = 0; g_page_focus = -1; g_page_wait = 0; g_start_direct = 0; live_req = 0;
    g_aa_app = -1; g_aa_app_seen = -1; g_pj = 1; g_reverse = 0; g_reverse_ms = 0; }
static void connect() { page_app_learn(); g_live_user = 1; g_focus_left = 0; g_btn_lost_ms = 0; g_ret = RET_NONE; g_page_focus = -1; g_aa_app = -1; g_aa_app_seen = -1;   /* onConnect, AA in the background */
    if (!g_live_disp && live_video_ready()) { g_start_direct = 1; auto_request(1); } }
static void reset(long t) { g_now = t; next_poll = next_tick = t; covered = 0; g_page_app = -1; on_at = off_at = 0; g_live_disp = 0; g_app_now = 6; g_video = 1; g_cic = 0; g_trig = 0; g_zbe_press_ms = g_zbe_rot_ms = 0; memset(g_bounce_hist, 0, sizeof g_bounce_hist); memset(g_view_ret_ms, 0, sizeof g_view_ret_ms); session(); }
static int bad = 0;
#define EXPECT(c, m) do { if (!(c)) { printf("BAD %s\n", m); ++bad; } else printf("ok  %s\n", m); } while (0)
/* the car, 22.12: AA shown, popup, auto return, focus ff, 5 ms later 00 */
static void popup_case() {
    reset(1390000); focus(1); upto(1512057); focus(0); upto(1517032);
    if (g_trig != 1) { printf("BAD auto return page not opened\n"); ++bad; }
    focus(1); g_now += 5; focus(0);
}
int main(int argc, char**) {
    if (argc > 1) {                                         /* replay: "t event value" on stdin; prints display changes */
        double t; char e[8]; int v, on = 0;
        while (scanf("%lf %7s %d", &t, e, &v) == 3) {
            long ms = (long)(t * 1000);
            if (e[0] == 'S') { reset(ms); on = 0; printf("S %d\n", v); continue; }
            while (g_now < ms) { upto(g_now + 10 < ms ? g_now + 10 : ms); if (g_live_disp != on) { on = g_live_disp; printf("%c %.2f\n", on ? '1' : '0', g_now / 1000.0); } }
            switch (e[0]) { case 'F': focus(v); break; case 'K': key(v & 255, v >> 8); break; case 'R': g_zbe_rot_ms = g_now; break; case 'C': connect(); break;
                case 'A': g_app_now = v; break; case 'V': g_video = v; break; case 'P': g_pj = v; break; case 'X': g_cic = v; break; case 'G': gear = v; zbe_rev(0, 0); break;
                case 'E': g_aa_polling = 0; live_req = 0; auto_request(4); upto(g_now + 400); if (on) printf("0 %.2f\n", g_now / 1000.0); on = 0; break; }
        }
        return 0;
    }
    popup_case(); upto(1530000); EXPECT(!g_live_disp, "car sequence: AA does not come up over the popup");
    upto(1580000); EXPECT(!g_live_disp && g_trig == 1, "50 s later: still away, page opened only once (no loop)");
    focus(1); upto(1583000); EXPECT(g_live_disp && g_live_user, "popup closed, page has the focus: AA is back");
    /* the owner's keys: whatever kept AA up, the first one leaves */
    reset(10000); focus(1); upto(20000); g_page_focus = 0;
    static const int cic[] = {7, 1, 3, 5, 4, 6};
    for (unsigned i = 0; i < sizeof cic / sizeof *cic; ++i) { reset(10000); focus(1); upto(20000); g_page_focus = 0; key(cic[i], 0); upto(21600); char m[80]; sprintf(m, "CIC key %d without page focus leaves AA", cic[i]); EXPECT(!g_live_disp && g_ret == RET_NONE, m); }
    reset(10000); focus(1); upto(20000); g_page_focus = 0; key(8, 1); key(11, 1); key(2, 1); key(-1, 0); upto(22000); EXPECT(g_live_disp, "keys for AA do not leave");
    reset(10000); focus(1); upto(20000); key(1, 0); EXPECT(g_live_user, "MENU with page focus: as before, waits for the focus loss"); g_now += 200; focus(0); upto(22000); EXPECT(!g_live_disp && g_ret == RET_NONE, "  then leaves");
    /* loss 0.2 s after display on (car log 2686.8), and a 20 ms blip while starting (2685.955) */
    reset(10000); focus(1); while (!g_live_disp) upto(g_now + 10); upto(g_now + 230); focus(0); g_now += 2; focus(0); upto(g_now + 3000); EXPECT(!g_live_disp, "loss 0.23 s after display on");
    reset(10000); focus(1); upto(10500); focus(0); g_now += 2; focus(0); g_now += 21; focus(1); upto(14000); EXPECT(g_live_disp, "20 ms blip while starting: AA comes up");
    /* normal cases */
    reset(10000); upto(14000); EXPECT(g_live_disp, "page never reports focus: starts"); key(1, 0); upto(16000); EXPECT(g_live_disp && g_live_user, "  and nothing leaves on a guess");
    reset(10000); focus(1); upto(20000); key(2, 1); g_now += 100; focus(0); EXPECT(g_live_user && g_trig == 1, "bounce: BACK, page opened again"); g_now += 30; focus(1); upto(25000); EXPECT(g_live_disp && !g_bounce_ms, "  AA stays");
    reset(10000); g_video = 0; focus(1); upto(12000); focus(0); g_video = 1; upto(16000); EXPECT(!g_live_disp, "page left while waiting for the phone: AA does not pop up"); focus(1); upto(20000); EXPECT(g_live_disp, "  page opened: AA");
    /* phone left AA (exit to car), CIC used, phone comes back: as before */
    reset(10000); focus(1); upto(20000); g_pj = 0; upto(22000); focus(0); upto(24000); g_pj = 1; upto(28000); EXPECT(g_live_disp, "phone left AA and returns: comes up as before"); key(1, 0); upto(29700); EXPECT(!g_live_disp, "  and MENU leaves it");
    /* reverse: while shown, and while starting */
    reset(10000); focus(1); upto(20000); gear = 2; zbe_rev(0, 0); upto(21500); EXPECT(!g_live_disp && g_ret == RET_TIMED, "reverse: AA leaves, auto return armed"); focus(0); g_app_now = 12; upto(25000); gear = 0; zbe_rev(0, 0); g_app_now = 6; upto(31500); EXPECT(g_trig == 1, "  page opened after reverse"); focus(1); upto(38000); EXPECT(g_live_disp, "  AA back");
    reset(10000); focus(1); upto(10500); gear = 2; zbe_rev(0, 0); focus(0); upto(14000); EXPECT(!g_live_disp, "reverse while starting: AA stays away"); gear = 0; zbe_rev(0, 0);
    /* popup during a start, closes while in reverse: AA 5 s after reverse, not at once; not while another view (PDC) is in front */
    for (int pdc = 0; pdc < 2; ++pdc) {
        popup_case(); upto(1530000); gear = 2; zbe_rev(0, 0); upto(1535000); focus(1); upto(1540000); EXPECT(!g_live_disp, "popup closes in reverse: no AA in reverse");
        gear = 0; zbe_rev(0, 0); if (pdc) { g_app_now = 12; upto(1560000); EXPECT(!g_live_disp && !g_live_user, "  PDC still in front 20 s later: no AA"); g_app_now = 6; }
        else { upto(1544900); EXPECT(!g_live_disp && !g_live_user, "  reverse off: nothing for 5 s"); }
        upto(g_now + 3500); EXPECT(g_live_disp, "  then AA is back"); EXPECT(g_trig == 1, "  without opening the page again");
    }
    popup_case(); upto(1530000); gear = 2; zbe_rev(0, 0); upto(1535000); focus(1); upto(1536000); focus(0); gear = 0; zbe_rev(0, 0); upto(1550000); EXPECT(!g_live_disp, "page lost again before: no AA"); focus(1); upto(1553000); EXPECT(g_live_disp, "  page back: AA");
    /* MENU within 2 s of display on: as later, opening the page does not bring AA back; a popup there does */
    reset(10000); focus(1); while (!g_live_disp) upto(g_now + 10); upto(g_now + 700); key(1, 0); g_now += 200; focus(0); upto(g_now + 3000); EXPECT(!g_live_disp && g_ret == RET_NONE, "MENU 0.9 s after display on: Connect needed, as later"); focus(1); upto(g_now + 4000); EXPECT(!g_live_disp, "  page opened: AA does not start by itself");
    /* PDC (application 11) in front without a focus loss: AA never comes up over it, and returns by itself */
    for (int at = 0; at <= 1500; at += 100) {
        reset(10000); if (at & 128) focus(1); upto(10000 + at); g_app_now = 11; upto(40000); char m[90];
        sprintf(m, "PDC %d ms after Connect: AA at most 250 ms over it (%d)", at, covered); EXPECT(!g_live_disp && covered <= (at < 1300 ? 0 : 250), m);
        g_app_now = 6; upto(50000); EXPECT(g_live_disp && g_live_user && g_aa_app != 11, "  view gone: AA is back by itself");
    }
    reset(10000); focus(1); upto(20000); g_app_now = 11; upto(30000); EXPECT(!g_live_disp && covered <= 250, "PDC while AA runs"); g_app_now = 6; upto(40000); EXPECT(g_live_disp, "  back");
    reset(10000); focus(1); upto(20000); g_app_now = 3; upto(30000); EXPECT(!g_live_disp && covered <= 500, "any other application: two ticks"); g_app_now = 6; upto(40000); EXPECT(g_live_disp, "  back");
    reset(10000); focus(1); upto(20000); g_app_now = 3; upto(20200); g_app_now = 6; upto(30000); EXPECT(g_live_disp && g_live_user, "application flickers for 0.2 s: AA stays");
    /* MENU during the view: AA stays away, no loop */
    for (int late = 0; late < 2; ++late) { reset(10000); if (late) { focus(1); upto(20000); } else upto(10500); g_app_now = 11; upto(g_now + 5000); key(1, 0); upto(g_now + 1000); g_app_now = 6; upto(g_now + 30000);
        EXPECT(!g_live_disp && !g_trig, "MENU during the PDC view: AA stays away"); g_app_now = 11; upto(g_now + 2000); g_app_now = 6; upto(g_now + 30000); EXPECT(!g_live_disp && !g_trig, "  view again: no loop"); connect(); upto(g_now + 3000); EXPECT(g_live_disp, "  Connect: AA"); }
    /* reverse */
    reset(10000); focus(1); upto(20000); covered = 0; gear = 2; zbe_rev(0, 0); upto(25000); EXPECT(covered <= 250, "reverse while AA runs: picture away in one tick"); gear = 0; zbe_rev(0, 0); upto(29900); EXPECT(!g_live_disp, "  not before 5 s"); upto(36000); EXPECT(g_live_disp, "  then back");
    reset(10000); gear = 2; zbe_rev(0, 0); connect(); upto(20000); EXPECT(!covered && !g_live_disp, "Connect in reverse: no picture"); gear = 0; zbe_rev(0, 0); upto(32000); EXPECT(g_live_disp, "  comes after reverse");
    /* Connect with the view in front; page in another application; application unknown; bounce */
    reset(10000); upto(20000); g_app_now = 11; upto(30000); connect(); upto(40000); EXPECT(!g_live_disp && g_page_app == 6 && covered <= 250, "Connect under the view: no picture"); g_app_now = 6; upto(50000); EXPECT(g_live_disp, "  then AA");
    g_app_now = 7; upto(60000); connect(); upto(65000); EXPECT(g_live_disp && g_page_app == 7, "page opened in another application: Connect works there"); g_app_now = 6;
    reset(10000); g_app_now = -1; g_page_app = -1; upto(15000); EXPECT(g_live_disp, "application unknown: AA starts as before");
    reset(10000); focus(1); upto(20000); key(2, 1); g_now += 100; focus(0); g_app_now = 3; upto(21000); g_app_now = 6; focus(1); upto(25000); EXPECT(g_live_disp && g_live_user, "bounce over another application: AA stays");
    /* review J1: the application changes for a while at every AA start: at most 3 automatic returns, then AA waits for its page */
    for (int blip = 600; blip <= 1600; blip += 500) { reset(10000); focus(1); int on = 0, was = 0; long bl = 0;
        while (g_now < 310000) { upto(g_now + 10); if (g_live_disp && !was) { ++on; g_app_now = 3; bl = g_now + blip; } was = g_live_disp; if (bl && g_now >= bl) { g_app_now = 6; bl = 0; } }
        char m[90]; sprintf(m, "application 3 for %d ms at every AA start: at most 3 returns (%d)", blip, on - 1); EXPECT(on >= 2 && on <= 4, m);
        focus(0); focus(1); upto(g_now + 3000); EXPECT(g_live_disp && g_live_user, "  page opened: AA resumes"); }
    { reset(10000); focus(1); int on = 0, was = 0; long bl = 0;
        while (g_now < 310000) { upto(g_now + 10); if (g_live_disp && !was) { ++on; bl = g_now + 1000; } was = g_live_disp; if (bl && g_now >= bl) { g_app_now = 11; if (g_now >= bl + 2000) { g_app_now = 6; bl = 0; } } }
        char m[90]; sprintf(m, "application 11 for 2 s after every AA start: at most 3 returns (%d)", on - 1); EXPECT(on >= 2 && on <= 4, m); }
    /* Connect with AA in the background, popup before the poll thread saw it */
    reset(10000); focus(1); upto(20000); key(1, 0); g_now += 200; focus(0); upto(23000); focus(1); upto(23100); next_poll = g_now + 900; connect(); upto(g_now + 200); focus(0); upto(g_now + 4000); EXPECT(!g_live_disp, "Connect, loss 0.2 s later: display does not stay on");
    focus(1); upto(g_now + 4000); EXPECT(g_live_disp, "  page back: AA");
    printf("PAGE FOCUS HOST TEST: %s\n", bad ? "FAILED" : "OK"); return bad != 0;
}
'''
parts = [cut('static void leave_aa('), cut('enum { LR_BOUNCE', ';\n'), cut('static int leave_reason('), cut('static void page_back('), cut('static void page_focus('),
         opt('static void key_leave(int key) {') or 'static void key_leave(int) {}\n', cut('static void ret_check() {'), cut('static int zbe_rev(void* self, void* msg) {')]
view = [opt('static void page_app_learn() {').split('\n')[0] or 'static void page_app_learn() {}', opt('static int view_in_front() {'), opt('static void view_left() {'), opt('static int view_guard() {') or 'static int view_guard() { return 0; }\n']
parts[4:4] = [x + '\n' for x in view]
code = code.replace('@ENUM@', re.search(r'enum \{ RET_NONE, RET_PAGE, RET_TIMED \};', src).group(0)).replace('@CUT@', ''.join(parts)).replace('@POLL@', poll)
d = tempfile.mkdtemp(); exe = os.path.join(d, 't')
open(exe + '.cpp', 'w').write(code)
subprocess.check_call(['g++', '-std=gnu++11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-but-set-variable', '-o', exe, exe + '.cpp'])
rc = subprocess.call([exe])
for log in sys.argv[2:]:
    S, cur, vid = [], None, False
    ln = [(no, float(m[1]), m[2]) for no, l in enumerate(open(log, errors='replace'), 1) for m in [re.match(r'\[(\d+\.\d+)\] (.*)', l)] if m]
    foc = -1
    for i, (no, t, x) in enumerate(ln):
        if x.startswith('=== create'): cur = None; foc = -1
        if x.startswith('focus page'): foc = int(x.endswith('ff'))
        if x.startswith('=== AA session'):
            cur = {'no': no, 't0': t, 'ev': [(t, 'V', 0)], 'on': [], 'foc': [(t, foc)], 'n': 0}; S.append(cur); vid = False
        if cur is None: continue
        e = cur['ev']; e_add = lambda k, v, dt=0: e.append((max(cur['t0'], t + dt), k, v))
        if re.match('AA video -> start|display start again|Preparing player', x):       # how did the CIC take this start?
            nx = next(((u, y) for _, u, y in ln[i + 1:] if re.match('Could not complete|display ON|Preparing player|user left|AA e|=== create', y)), (t, ''))
            if nx[1].startswith('Could'): e_add('X', 2, -0.6)
            elif nx[1].startswith('Prep') and nx[0] - t > 1.5: e_add('X', 1, -0.6); e.append((nx[0] - 0.05, 'X', 0))
            elif nx[1].startswith('display ON'): e_add('X', 0, -0.6)
        if x.startswith('focus page'): e_add('F', foc); cur['foc'].append((t, foc))
        elif x.startswith('page back'): e_add('A', 6)       # not in the log, but 'another application' never follows
        elif x.startswith('ZBE key/state'):
            k = x.split()[-7:] if x.endswith('(AA)') else x.split()[-6:]; k = [int(v) for v in k[:6]]
            if (k[4] if k[2] == 29 else k[1]) and k[0] >= 0: e_add('K', k[0] | (k[5] & 1) << 8)
        elif x.startswith('ZBE rot'): e_add('R', 0)
        elif x.startswith('reverse gear='): e_add('G', int(x.split('=')[1]))
        elif x.startswith('AA video -> start'):
            if not vid: e_add('V', 1, -0.5); vid = True
            e_add('P', 1, -0.5)
        elif x.startswith('AA exit'): e_add('P', 0, -0.5)
        elif x.startswith('Preparing player') and not any('start display' in y for _, u, y in ln[max(0, i - 12):i] if t - u < 0.9): e_add('P', 1, -0.02); e_add('C', 0)
        elif re.match(r'(AA runs in application|another application in front of AA|auto return: active application now)=', x): e_add('A', int(x.split('=')[1]), -2.2 if x[0] == 'a' and x[1] == 'n' else -1.2 if x[0] == 'a' else 0)
        elif x.startswith('display ON'): cur['on'].append([t, None]); e_add('A', 6)
        elif x.startswith('display OFF') and cur['on']: cur['on'][-1][1] = t
        if x.startswith('AA ended') or i + 1 == len(ln): e_add('E', 0); cur['end'] = t; cur = None
    S = [s for s in S if 'end' in s]
    inp = ''.join('%.3f S %d\n' % (s['t0'], i) + ''.join('%.3f %s %d\n' % v for v in sorted(s['ev'], key=lambda v: v[0])) for i, s in enumerate(S))
    out = subprocess.run([exe, 'replay'], input=inp, capture_output=True, text=True).stdout.split('\n')
    sim = {}
    for l in out:
        if l.startswith('S '): cur = sim.setdefault(int(l[2:]), [])
        elif l.startswith('1 '): cur.append([float(l[2:]), None])
        elif l.startswith('0 ') and cur: cur[-1][1] = float(l[2:])
    n = diff = nofocus = 0
    for i, s in enumerate(S):
        on = lambda iv, t: any(a <= t and (b is None or t < b) for a, b in iv)
        near = lambda t: any(abs(t - e) < 4.5 for iv in (s['on'], sim.get(i, [])) for p in iv for e in p if e)
        t = s['t0']; run = None
        while t < s['end']:
            n += 1; a, b = on(s['on'], t), on(sim.get(i, []), t)
            f = [v for u, v in s['foc'] if u <= t][-1]
            if a != b and (not near(t) or run):
                if run is None: run = [t, t, a, f]
                run[1] = t
            elif run: pass
            if run and (a == b or t + 0.5 >= s['end']):
                ok = run[2] and run[3] == 0; nofocus += ok; diff += not ok
                print('  %s line %d: %.0f..%.0f s, car %s, now %s, page focus %d%s' % (os.path.basename(log), s['no'], run[0], run[1], 'on' if run[2] else 'off', 'off' if run[2] else 'on', run[3], '' if ok else '  <-- DIFFERENT')); run = None
            t += 0.5
    print('%s: %d sessions, %d starts, %d seconds compared: %d stretches now without AA because the page had no focus, %d other differences' % (os.path.basename(log), len(S), sum(len(s['on']) for s in S), n // 2, nofocus, diff))
    if diff: rc = 1
sys.exit(rc)
