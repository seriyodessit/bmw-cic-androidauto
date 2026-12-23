#!/usr/bin/env python3
"""upstream-1218 host test (PLAN 07.12, PDC screen thrown to "Connect"): the plugin's ret_check() is cut
out of AAPlugin.cpp, compiled with gcc against stubs (clock, active application, projection, page
trigger) and driven through parking scenarios:
  - PDC/camera (another application) in front: never opens the plugin page, however long;
  - application AA ran in back for 2 polls and the 4 s / 5 s delays over: opens the page;
  - active application unknown, or not known at arming: no auto return (RET_PAGE);
  - phone left AA (projection 0): cancelled (RET_NONE);
  - iDrive used after the loss: RET_PAGE;
  - sampling: one stray sample does not change the application AA runs in.
usage: ret_guard_host_test.py <AAPlugin.cpp>"""
import os, re, subprocess, sys, tempfile
src = open(sys.argv[1]).read()
fn = src[src.index('static void ret_check() {'):]
fn = fn[:fn.index('\n}\n') + 3]
enum = re.search(r'enum \{ RET_NONE, RET_PAGE, RET_TIMED \};', src).group(0)
c = r'''
#include <stdio.h>
%(enum)s
static long g_now;
static long mono_ms(void) { return g_now; }
static int g_app_now = -1, g_proj = 1, g_trig = 0;
static int active_app(void) { return g_app_now; }
static int proj(void) { return g_proj; }
static int (*g_aa_proj)(void) = proj;
static void alog(const char* s) { (void)s; }
static void alog_val(const char* s, int v) { (void)s; (void)v; }
static void zbe_release(void) {}
static void trigger_main(const char* s) { (void)s; ++g_trig; }
static volatile int g_zbe_held, g_bounce_ms, g_live_disp, g_live_user, g_aa_polling = 1, g_reverse, g_focus_left;
static long g_live_disp_ms;
static int g_left;
static void leave_aa(const char* s) { (void)s; g_live_user = 0; g_focus_left = 1; ++g_left; }
static volatile long g_zbe_held_ms, g_zbe_press_ms, g_zbe_rot_ms, g_reverse_ms;
static volatile int g_ret = RET_NONE, g_ret_tries;
static volatile long g_ret_loss_ms, g_ret_next_ms;
static volatile int g_aa_app = -1, g_ret_app = -1;
static int g_aa_app_seen = -1, g_ret_same = 0, g_ret_app_log = -2;
static volatile int g_page_wait, g_page_focus = -1; static void page_back(void) {} static int view_in_front(void) { return 0; }
%(fn)s
static void arm(long t, int app) { g_ret = RET_TIMED; g_ret_loss_ms = t; g_ret_tries = 0; g_ret_next_ms = t;
    g_ret_app = app; g_ret_same = 0; g_ret_app_log = -2; g_live_user = 0; g_focus_left = 1; g_trig = 0;
    g_zbe_press_ms = 0; g_zbe_rot_ms = 0; g_proj = 1; }
static int tick(int app) { g_now += 1000; g_app_now = app; ret_check(); return g_trig; }
static int bad;
#define EXPECT(c, m) do { if (!(c)) { printf("BAD %%s\n", m); ++bad; } else printf("ok  %%s\n", m); } while (0)
int main(void) {
    int i;
    /* sampling: two equal samples while AA is on screen; one stray value is ignored */
    g_now = 100000; g_live_disp = 1; g_live_user = 1; g_focus_left = 0; g_live_disp_ms = g_now;
    tick(12); tick(12); EXPECT(g_aa_app == -1, "first 2 s after display start: nothing learned");
    tick(7); tick(7); EXPECT(g_aa_app == 7, "then 7,7 -> AA application 7");
    tick(12); tick(7);
    EXPECT(g_aa_app == 7 && g_left == 0 && g_live_user, "one stray 12: nothing");
    tick(12); tick(12);
    EXPECT(g_aa_app == 7 && g_left == 1 && g_ret == RET_TIMED && g_ret_app == 7, "12,12 with AA up: leave AA, armed for 7, not re-learned");
    tick(12); tick(12); tick(12); tick(12); tick(12);
    EXPECT(g_trig == 0, "PDC still in front: page not opened");
    tick(7); tick(7);
    EXPECT(g_trig == 1, "back in 7 for 2 polls: page opened");
    g_live_disp = 0;
    /* reverse: PDC (app 12) for 60 s after reverse off -> never the page */
    arm(g_now, g_aa_app); g_reverse = 1; g_reverse_ms = g_now;
    for (i = 0; i < 10; ++i) tick(12);
    g_reverse = 0; g_reverse_ms = g_now;
    for (i = 0; i < 60; ++i) tick(12);
    EXPECT(g_trig == 0 && g_ret == RET_TIMED, "PDC in front 60 s after reverse off: page never opened, still armed");
    /* PDC closes by itself -> back in app 7: 1st poll no, 2nd poll yes (delays long over) */
    tick(7); EXPECT(g_trig == 0, "app back, 1st poll: wait");
    tick(7); EXPECT(g_trig == 1, "app back, 2nd poll: plugin page opened (auto return)");
    /* a stray PDC poll between resets the 2-poll count */
    arm(g_now, 7); g_reverse_ms = 0;
    for (i = 0; i < 5; ++i) tick(12);
    tick(7); tick(12); tick(7);
    EXPECT(g_trig == 0, "7,12,7: not 2 equal polls yet");
    tick(7); EXPECT(g_trig == 1, "7,7: opened");
    /* popup: 4 s delay still applies */
    arm(g_now, 7); tick(7); tick(7); tick(7);
    EXPECT(g_trig == 0, "popup: no page before 4 s");
    tick(7); EXPECT(g_trig == 1, "popup: page at 4 s");
    /* unknown active application (checks failed) -> no auto return */
    arm(g_now, 7); for (i = 0; i < 10; ++i) tick(-1);
    EXPECT(g_trig == 0 && g_ret == RET_PAGE, "active application unknown: RET_PAGE, never opened");
    /* not known at arming (AA shown < 2 polls) -> no auto return */
    arm(g_now, -1); for (i = 0; i < 10; ++i) tick(7);
    EXPECT(g_trig == 0 && g_ret == RET_PAGE, "application not known at arming: RET_PAGE");
    /* phone left AA -> cancelled */
    arm(g_now, 7); g_proj = 0; for (i = 0; i < 10; ++i) tick(7);
    EXPECT(g_trig == 0 && g_ret == RET_NONE, "phone left AA: cancelled (RET_NONE)");
    /* iDrive used after the loss -> RET_PAGE */
    arm(g_now, 7); tick(12); g_zbe_press_ms = g_now; for (i = 0; i < 10; ++i) tick(7);
    EXPECT(g_trig == 0 && g_ret == RET_PAGE, "iDrive used after the loss: RET_PAGE");
    printf("RET GUARD HOST TEST: %%s\n", bad ? "FAILED" : "OK");
    return bad != 0;
}
''' % {'enum': enum, 'fn': fn}
d = tempfile.mkdtemp()
open(os.path.join(d, 't.c'), 'w').write(c)
subprocess.check_call(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                       '-o', os.path.join(d, 't'), os.path.join(d, 't.c')])
sys.exit(subprocess.call([os.path.join(d, 't')]))
