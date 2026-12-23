#!/usr/bin/env python3
"""joint1: the real geometry_hold(), picture_hide() and menu_restore() of AAPlugin.cpp against a fake layer manager:
the AA layer (26) is never made visible under a PDC / camera view or while stopping, and is hidden at once.
usage: view_layer_host_test.py <AAPlugin.cpp>"""
import os, subprocess, sys, tempfile
src = open(sys.argv[1]).read()
def cut(a):
    s = src[src.index('\n' + a) + 1:]; return s[:s.index('\n}\n') + 3]
c = r'''
#include <stdio.h>
namespace bmw { struct PluginApp {}; }
struct { int stopping; } g_iba;
static int alpha[300], g_view;
static void set_alpha(void*, unsigned i, unsigned a) { alpha[i] = (int)a; }
static unsigned long vt[4] = {0, 0, 0, 0}; static unsigned long* mgr[1] = {vt};
static unsigned lmgr_set_slot() { return 2; }
static int g_iba_layer = 1, sink; static void *g_iba_sink = &sink, *g_iba_mgr = mgr;
static short g_geo_seen[2][4]; static int g_geo_stable, g_geo_ticks, g_geo_visible;
static void geo_read(short r[2][4]) { for (int i = 0; i < 8; ++i) r[i / 4][i % 4] = 5; }
static void iba_apply_geometry(bmw::PluginApp*) {}
static void alog(const char*) {}
static int view_in_front() { return g_view; }
static int g_menu_hidden = 1, g_menu_idx = 0, g_menu_saved = 200, g_menu_reasserts, g_menu_hold_on; static long g_menu_last;
typedef void (*LmgrShow)(int*, int, int); static LmgrShow lmgr_show_fn() { return 0; }
''' + cut('static void menu_restore() {') + (cut('static void picture_hide() {') if '\nstatic void picture_hide() {' in src else 'static void picture_hide() {}\n') + cut('static void geometry_hold(') + r'''
static int bad;
static void expect(int ok, const char* m) { printf("%s %s\n", ok ? "ok " : "BAD", m); bad += !ok; }
int main() {
    bmw::PluginApp a; vt[2] = (unsigned long)&set_alpha;
    g_view = 1; for (int i = 0; i < 40; ++i) geometry_hold(&a);
    expect(alpha[26] == 0, "view in front: the layer never becomes visible");
    g_view = 0; g_iba.stopping = 1; geometry_hold(&a); expect(alpha[26] == 0, "stopping: not visible");
    g_iba.stopping = 0; geometry_hold(&a); expect(alpha[26] == 255 && g_geo_visible, "no view: visible");
    picture_hide(); expect(alpha[26] == 0 && alpha[0] == 200 && !g_menu_hidden, "hide: layer off, menu layer back");
    g_iba.stopping = 1; for (int i = 0; i < 40; ++i) geometry_hold(&a); expect(alpha[26] == 0, "  stays off until the stop");
    g_iba_layer = 0; alpha[26] = 7; picture_hide(); expect(alpha[26] == 7, "no layer of ours: nothing touched");
    printf("VIEW LAYER HOST TEST: %s\n", bad ? "FAILED" : "OK"); return bad != 0;
}
'''
d = tempfile.mkdtemp(); f = os.path.join(d, 't.cpp'); open(f, 'w').write(c)
subprocess.check_call(['g++', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-o', d + '/t', f])
sys.exit(subprocess.call([d + '/t']))
