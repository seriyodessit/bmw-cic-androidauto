#!/usr/bin/env python3
"""hud-send host test (hud_replay.py runs the same model with a car log).
  hud_send_host_test.py <repo>                       pictures/commands (hud_send.h) + the tick logic cut out of AAPlugin.cpp,
                                                     run against a small model of the HUD terminal
  hud_send_host_test.py <repo> <HmiMain> <CicHigh>   also: every fingerprint, vtable entry and offset constant against the
                                                     two images of this car (called by build_plugin.sh)"""
import os, re, struct, subprocess, sys, tempfile
R = sys.argv[1]
src = open(R + '/src/plugin/AAPlugin.cpp').read()
hdr = open(R + '/src/plugin/hud_send.h').read()
def cut(a, b):
    i = src.index(a); return src[i:src.index(b, i)]

if len(sys.argv) > 3:
    def image(p):
        d = open(p, 'rb').read(); ph = struct.unpack_from('<I', d, 28)[0]
        seg = [struct.unpack_from('<8I', d, ph + 32 * i) for i in range(struct.unpack_from('<H', d, 44)[0])]
        def rd(v, n):
            for t, o, va, _, fs, *_r in seg:
                if t == 1 and va <= v and v + n <= va + fs: return d[o + v - va:o + v - va + n]
            raise SystemExit('address %#x not in image' % v)
        return rd
    h, c = image(sys.argv[2]), image(sys.argv[3])
    w = lambda rd, v: struct.unpack('<I', rd(v, 4))[0]
    def fnv(b):
        x = 2166136261
        for y in b: x = ((x ^ y) * 16777619) & 0xffffffff
        return x
    fps = re.findall(r'\{0x([0-9a-f]{8})UL, (0x[0-9a-f]+), 0x([0-9a-f]{8})u\}', hdr)
    assert len(fps) == 15
    for a, n, f in fps: assert fnv(h(int(a, 16), int(n, 16))) == int(f, 16), a
    k = {m[0]: int(m[1], 0) for m in re.findall(r'(HUD[A-Z]*_\w+) = (0x[0-9a-f]+|\d+)', hdr)}
    assert w(h, k['HUD_SLOT_UNKNOWN']) == 0x08a603cc and w(h, k['HUD_SLOT_GATE']) == 0x08a5bd4c
    assert k['HUD_SLOT_UNKNOWN'] == k['HUD_VT_TERM'] + 36
    assert h(k['HUD_RET_UNKNOWN'] - 4, 2) == bytes.fromhex('0b40')              # jsr @r0, reply dispatch
    assert h(0x08a69292, 2) == bytes.fromhex('8364')                            # mov r8,r4: the message is in r8
    code = bytes(int(x, 16) for x in re.search(r'kHudcCode\[16\] = \{([^}]*)\}', hdr).group(1).split(','))
    assert c(k['HUDC_CODE'], 16) == code
    for i, name in enumerate(('HUDR_VP0', 'HUDR_VP20', 'HUDR_VP72')): assert w(c, 0x088f9680 + 4 * i) == k[name]
    assert struct.unpack('<H', c(0x08059dc2, 2))[0] == k['HUDR_SIZE']
    assert struct.unpack('<H', c(0x088f75b0, 2))[0] + 4 == k['HUDR_FRAME']
    assert w(h, 0x0878d2a8) + 0x0878d2a0 + w(h, 0x0878d2a0) & 0xffffffff == k['HUD_SPEEDSRV']   # getInstance's literal
    for v, off, handler in (('HUD_VT_CARSPEED', 24, 0x08a2efb4), ('HUD_VT_CARSPEED2', 24, 0x08a318e0)): assert w(h, k[v] + off) == handler
    assert struct.unpack('<H', h(0x0878d606, 2))[0] == k['HUD_CARSPEED'] and struct.unpack('<H', h(0x0878d71a, 2))[0] == k['HUD_CARSPEED2']
    print('HUD IMAGES OK: 15 fingerprints, 2 vtable entries, renderer constants')

test = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hud_send.h"
static int g_logs = 1, g_e61 = 1;
static void alog(const char* s) { printf("  log %s\n", s); }
static unsigned put_str(char* b, unsigned n, const char* s) { while (*s) b[n++] = *s++; return n; }
static unsigned put_int(char* b, unsigned n, int v) { return n + (unsigned)sprintf(b + n, "%d", v); }
struct HudProbe { void* fn; };
static HudProbe g_hud_pr[2]; static int g_bmw_at = -1;     /* BMW guidance starts after this many more commands */
static int g_deaf = 0, g_owed = 0;                         /* the HUD answers nothing / answers on their way: two per command, before the next tick */
static HudAreas g_hud_ar; static volatile int g_hud_ar_ok = 0;
static int g_hud_send = 0, g_hud_off = 0, g_hud_why = -1; static HudQ g_hud_q; static HudState g_hud_st;
static volatile unsigned g_hud_good = 0, g_hud_refused = 0, g_hud_wired = 0, g_hud_unwired = 0;
@STATE@
typedef int (*fn_hud)(int*, char*, char*);
static int g_conn = 1, g_fail = 0, g_have = 0, g_sent = 0; static HudFrame g_in;
static int lib(int* v, char* d, char* u) { if (g_have) { memcpy(v, &g_in.icon, 16); strcpy(d, g_in.dist); strcpy(u, g_in.unit); } return g_have; }
static fn_hud g_aa_hud = lib;
static int hud_hook() { return 1; }
static long g_now = 100000; static long mono_ms() { return g_now; }
static int g_stand = 1, g_hud_tested = 0; static int hud_standing() { return g_stand; }
static int g_looked = 0; static void hud_look() { ++g_looked; g_hud_off = 1; }
static char* hud_function() { static char c; return g_conn ? &c : 0; }
static int g_bad = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); ++g_bad; } } while (0)
/* the HUD terminal: what is visible */
static void bmw_starts();
static int g_switched = 0; static int vis[256], polys[256], colour[256], tip[256], tipx[256]; static char text[256][20];   /* tip: heading of the arrow head, -1 = none */
static int hud_send_cmd(char*, const HudCmd* c) {
    if (g_fail) { --g_fail; return 0; }
    unsigned char o[64]; unsigned n = hud_wire(o, 0x102, 0, c->fkt, c->d, c->len), a = c->d[1];
    CHECK(n == 12u + c->len && o[1] == n && o[3] == 1 && c->d[0] == 0 && hud_ours(o[6], o[8] << 8 | o[9], o[10]), "wire %x", c->fkt);
    ++g_sent; g_owed += 2;
    CHECK(g_bmw_at, "command after BMW started: %x", c->fkt);
    switch (c->fkt) {
    case 0x204: CHECK(c->len == 3, "len"); vis[a] = c->d[2]; break;
    case 0x20e: CHECK(c->len == 4 && vis[a], "switch from hidden %u", a); ++g_switched; vis[a] = 0; vis[c->d[3]] = 1; break;
    case 0x210: { int k = 0; for (int i = 3; i + 3 < c->len; i += 2) text[a][k++] = (char)c->d[i + 1]; text[a][k] = 0;
        CHECK(!c->d[2] && !c->d[c->len - 1] && !c->d[c->len - 2], "text end"); break; }
    case 0x21b: colour[a] = c->d[2]; break;
    case 0x220: polys[a] = 0; tip[a] = -1; break;
    case 0x21d: {
        int m = c->d[5], x[4], y[4], sg = 0;
        CHECK(c->d[4] == 3 && (m == 3 || m == 4) && c->len == 6 + 4 * m && (c->d[2] << 8 | c->d[3]) == polys[a] + 1 && !vis[a], "polygon head");
        for (int i = 0; i < m; ++i) { x[i] = c->d[6 + 4 * i] << 8 | c->d[7 + 4 * i]; y[i] = c->d[8 + 4 * i] << 8 | c->d[9 + 4 * i];
            CHECK(x[i] >= 32 && x[i] <= 94 && y[i] >= 32 && y[i] <= 94, "point %d,%d", x[i], y[i]); }
        for (int i = 0; i < m; ++i) { int j = (i + 1) % m, k = (i + 2) % m, z = (x[j] - x[i]) * (y[k] - y[j]) - (y[j] - y[i]) * (x[k] - x[j]);
            if (z) { CHECK(!sg || (z > 0) == (sg > 0), "not convex"); sg = z; } }
        if (m == 3) { double h = atan2(x[2] - (x[0] + x[1]) / 2.0, (y[0] + y[1]) / 2.0 - y[2]) * 57.29578; tipx[a] = x[2]; tip[a] = (int)(h < 0 ? h + 360.5 : h + 0.5) % 360; }
        CHECK(sg, "flat polygon"); ++polys[a]; break; }
    }
    if (g_bmw_at > 0 && !--g_bmw_at) bmw_starts();
    return 1;
}
@CUT@
static unsigned char g_rg[160];
static void rg(int valid, int on) { unsigned long v = (unsigned long)valid, o = (unsigned long)on; memcpy(g_rg + 100, &v, sizeof v); memcpy(g_rg + 124, &o, sizeof o); g_hud_pr[0].fn = g_rg; }
/* as CicHigh does: 4 off, 5 on, nothing cleared */
static void bmw_starts() { rg(1, 1); vis[4] = 0; vis[5] = 1; }
static void tick(int playing, int n) { while (n--) { int b = g_sent; g_now += 250; if (!g_deaf) g_hud_good = g_hud_good + g_owed; g_owed = 0; hud_send_tick(playing); CHECK(g_sent - b <= 14, "burst"); } }
static void set(int icon, int left, int ex, int ang, const char* d, const char* u) { g_in.icon = icon; g_in.left = left; g_in.exitno = ex; g_in.angle = ang; strcpy(g_in.dist, d); strcpy(g_in.unit, u); g_have = 1; }
static int blank() { return !vis[1] && !polys[4] && !polys[5] && !text[2][0] && !text[3][0]; }
#define CONNECT() do { @CONNECT@ g_hud_ar_ok = 1; } while (0)
int main() {
    /* renderer object -> areas */
    static unsigned char o[HUDR_SIZE];
    #define W(at, v) do { unsigned x_ = (unsigned)(v); memcpy(o + (at), &x_, 4); } while (0)
    HudAreas a;
    CHECK(!hud_areas_from(o, &a), "zero object");
    W(0, HUDR_VP0); W(20, HUDR_VP20); W(72, HUDR_VP72); o[HUDR_KIND] = 1;
    CHECK(!hud_areas_from(o, &a), "areas not created yet");
    W(HUDR_FRAME, 1); W(HUDR_ROAD, 2); W(HUDR_DIST, 3); W(HUDR_ICON1, 4); W(HUDR_ICON2, 5);
    CHECK(hud_areas_from(o, &a) && a.frame == 1 && a.road == 2 && a.dist == 3 && a.a == 4 && a.b == 5, "areas");
    o[HUDR_KIND] = 2; CHECK(!hud_areas_from(o, &a), "other kind"); o[HUDR_KIND] = 1;
    W(HUDR_ICON2, 4); CHECK(!hud_areas_from(o, &a), "same area twice"); W(HUDR_ICON2, 6); CHECK(!hud_areas_from(o, &a), "other number than this car's");
    /* memory map of the process to be searched */
    { static char m[4000]; int n = 0; for (int i = 0; i < 8; ++i) n += sprintf(m + n, "x /dev/mem           @3810%d000 (       0)         12K\n", i);
      CHECK(hud_maps_safe(m, n), "car map"); CHECK(!hud_maps_safe(m, 200), "short map"); CHECK(!hud_maps_safe("", 0), "no map");
      int k = n + sprintf(m + n, "  /dev/mem           @0b000000 (       0)         12K\n"); CHECK(!hud_maps_safe(m, k), "hardware in range");
      k = n + sprintf(m + n, "  /dev/mem           @b000000 (       0)         12K\n"); CHECK(!hud_maps_safe(m, k), "7 digits");
      k = n + sprintf(m + n, "  /dev/mem     \n"); CHECK(!hud_maps_safe(m, k), "no address");
      k = n + sprintf(m + n, "  /dev/mem  @381"); CHECK(!hud_maps_safe(m, k), "cut off"); }
    /* header bytes: "show area 1" to device 0x0102 instance 0 */
    static const unsigned char want[15] = {0, 15, 2, 1, 1, 2, 0x82, 0, 2, 4, 6, 1, 0, 1, 1}, d3[3] = {0, 1, 1}; unsigned char w[64];
    CHECK(hud_wire(w, 0x102, 0, 0x204, d3, 3) == 15 && !memcmp(w, want, 15), "wire bytes");
    CHECK(!hud_wire(w, 0x102, 0, 0x204, d3, 1) && !hud_wire(w, 0x102, 0, 0x204, 0, 3) && !hud_wire(w, 1, 0, 0x204, d3, 41), "wire limits");
    CHECK(!hud_ours(0x82, 0xc01, 6) && !hud_ours(0x82, 0x204, 1) && !hud_ours(0x42, 0x204, 6), "foreign messages pass");
    /* nothing without "send", areas, BMW state or connection */
    rg(1, 0); set(HP_TURN, 1, 0, 0, "260", "m");
    tick(1, 3); CHECK(!g_sent, "hud.txt without send");
    g_hud_send = 2; tick(1, 3); CHECK(!g_sent && g_looked == 1, "look sends nothing"); g_hud_off = 0;
    g_hud_send = 1; tick(1, 3); CHECK(!g_sent, "areas not read");
    g_hud_ar.frame = 1; g_hud_ar.road = 2; g_hud_ar.dist = 3; g_hud_ar.a = 4; g_hud_ar.b = 5; g_hud_ar_ok = 1;
    rg(0, 0); tick(1, 3); CHECK(!g_sent, "BMW state unknown"); rg(1, 1); tick(1, 3); CHECK(!g_sent, "BMW guides");
    g_hud_pr[0].fn = 0; tick(1, 3); CHECK(!g_sent, "no BMW probe"); rg(1, 0);
    g_conn = 0; tick(1, 3); CHECK(!g_sent, "not connected"); g_conn = 1;
    tick(0, 3); CHECK(!g_sent, "AA not on screen");
    { set(HP_TURN, 1, 0, 0, "260", "m"); int b = g_sent; tick(1, 10); CHECK(g_sent == b, "waits 3 s for a new proxy"); tick(1, 4); }
    /* every picture */
    for (int icon = HP_STRAIGHT; icon <= HP_START; ++icon) for (int left = 0; left < 2; ++left) for (int ang = 0; ang <= 360; ang += icon == HP_ROUND ? 10 : 360) {
        set(icon, left, icon == HP_ROUND ? 2 : 0, ang, "1.5", "km"); tick(1, 4);
        int s = vis[4] ? 4 : 5;
        CHECK(vis[1] && vis[2] && vis[3] && vis[4] + vis[5] == 1 && polys[s] >= (icon == HP_START ? 1 : 2) && !polys[9 - s] && colour[s] == 2, "picture %d", icon);
        static const int head[9] = {-1, 0, 45, 90, 135, 180, 0, -1, -1};      /* where the arrow must point */
        int w = icon == HP_ROUND ? (ang ? ((180 - ang + 367) / 15 * 15) % 360 : -1) : head[icon];
        if (left && w > 0) w = 360 - w;
        CHECK(w < 0 ? tip[s] < 0 : tip[s] >= 0 && abs((tip[s] - w + 540) % 360 - 180) <= 4, "icon %d left %d angle %d points to %d, not %d", icon, left, ang, tip[s], w);
        if (icon == HP_UTURN) CHECK(left ? tipx[s] < 63 : tipx[s] > 63, "u-turn side");
        CHECK(!strcmp(text[3], "1.5 km") && !strcmp(text[2], icon == HP_ROUND ? "2" : ""), "texts '%s' '%s'", text[3], text[2]);
    }
    { int b = g_sent; tick(1, 5); CHECK(g_sent == b, "same frame sent again"); set(HP_START, 1, 0, 360, "0", "m"); tick(1, 1); CHECK(g_sent == b + 1 && !strcmp(text[3], "0 m"), "distance only"); }
    /* goes away: stale data / AA off the screen, also with a picture still queued */
    g_have = 0; tick(1, 1); CHECK(blank(), "cleared when stale"); { int b = g_sent; tick(1, 3); CHECK(g_sent == b, "quiet"); }
    set(HP_ROUND, 0, 12, 90, "99999", "km"); tick(1, 1); CHECK(g_hud_q.at < g_hud_q.n, "queue open"); tick(0, 1); CHECK(blank(), "cleared mid-picture");
    /* BMW starts: silence at once, ours again after */
    tick(1, 3); CHECK(vis[1] && !strcmp(text[2], "12"), "shown"); rg(1, 1); { int b = g_sent; tick(1, 3); tick(0, 2); CHECK(g_sent == b, "BMW has priority"); }
    rg(1, 0); { int b = g_sent; tick(1, 11); CHECK(g_sent == b, "waits 3 s after BMW (F1)"); tick(1, 5); CHECK(g_sent > b && vis[1] && !strcmp(text[2], "12"), "back"); }
    /* review F2: at rest our arrow is in area 4 only; BMW guidance starting after any single command: not one more command, and
     * our arrow can stay (area 5) only while it is being redrawn */
    { static const int fr[4][2] = {{HP_TURN, 0}, {HP_ROUND, 90}, {HP_STRAIGHT, 0}, {HP_ROUND, 270}}; int stay = 0, cases = 0;
      for (int k = 0; k < 4; ++k) for (int first = 0; first < 2; ++first) for (int n = 1; ; ++n) {
        rg(1, 0); g_have = 0; tick(1, 30); set(fr[k][0], 0, 0, fr[k][1], "80", "m");
        if (!first) { tick(1, 20); CHECK(vis[4] && polys[4] && !vis[5] && !polys[5] && !g_hud_ack, "at rest in area 4"); set(fr[(k + 1) & 3][0], 1, 0, fr[(k + 1) & 3][1], "300", "m"); }
        int b = g_sent; g_bmw_at = n; tick(1, 20);
        if (g_bmw_at > 0) { g_bmw_at = -1; CHECK(g_sent - b == n - 1 || n == 1, "count"); CHECK(!polys[5] && vis[4], "rest again"); CHECK(n > 10, "nothing sent"); break; }
        CHECK(g_sent == b + n && !g_hud_left, "silent after BMW started"); ++cases;
        if (first) CHECK(!polys[5], "first picture uses area 5"); else stay += polys[5] != 0;
        g_have = 0; tick(0, 3); CHECK(g_sent == b + n, "leaving AA then sends nothing"); g_bmw_at = -1;
      }
      printf("BMW start after each single command: %d cases, arrow left in area 5 in %d (only while redrawing)\n", cases, stay); CHECK(cases > 100, "cases");
      rg(1, 0); tick(1, 30); }
    /* no tick ends with one picture and the other one's distance or exit number: every change of picture */
    { int n = 0; for (int from = HP_STRAIGHT; from <= HP_START; ++from) for (int to = HP_STRAIGHT; to <= HP_START; ++to) for (int ang = 0; ang < 2; ++ang) {
        g_have = 0; tick(1, 30); set(from, 0, from == HP_ROUND ? 1 : 0, from == HP_ROUND ? 90 : 0, "10", "m"); tick(1, 30); CHECK(vis[4] && !strcmp(text[3], "10 m"), "pair: start");
        set(to, 1, to == HP_ROUND ? 3 : 0, ang && to == HP_ROUND ? 270 : 0, "800", "m"); int sw = 0; g_switched = 0; ++n;
        for (int t = 0; t < 20; ++t) { tick(1, 1); sw = g_switched; CHECK(vis[4] + vis[5] == 1 && polys[vis[4] ? 4 : 5], "pair: no arrow");
            CHECK(!strcmp(text[3], sw ? "800 m" : "10 m") && !strcmp(text[2], sw ? to == HP_ROUND ? "3" : "" : from == HP_ROUND ? "1" : ""), "wrong pair %d -> %d, tick %d: %s %s", from, to, t, text[3], text[2]); }
        CHECK(sw && vis[4], "pair: end"); }
      printf("changes of picture: %d, never a wrong pair\n", n); }
    /* the HUD does not accept "empty area 5": our picture is taken away, not left half done; same if it only stops answering */
    for (int how = 0; how < 2; ++how) {
        CONNECT(); set(HP_TURN, 0, 0, 0, "80", "m"); tick(1, 20); CHECK(vis[1] && !g_hud_ack, "shown"); set(HP_TURN, 1, 0, 0, "70", "m"); tick(1, 1); CHECK(polys[5], "empty 5 waits for a tick of its own");
        g_deaf = 1; tick(1, 1); if (how) g_hud_refused = g_hud_refused + 1; CHECK(!polys[5] && g_hud_ack == 1, "sent"); int b = g_sent; set(HP_SHARP, 1, 0, 0, "60", "m"); tick(1, 7); CHECK(g_sent == b, "waits for the answer");
        g_deaf = 0; tick(1, 14); CHECK(blank() && g_hud_fail == 1 && !vis[1], "not accepted: taken away"); tick(1, 3); CHECK(g_hud_off && !g_hud_left, "then off");
    }
    /* a clear nobody answers is repeated every 5 s, then given up */
    CONNECT(); tick(1, 20); CHECK(vis[1], "shown"); g_deaf = 1; g_have = 0; { int b = g_sent; tick(1, 20 * 21 + 10); CHECK(g_hud_off && g_hud_left && g_sent - b == 100, "unanswered clear: %d", g_sent - b); } g_deaf = 0;
    /* Connect while a clear is unanswered: sent again, not taken for accepted (review M1) */
    CONNECT(); set(HP_TURN, 0, 0, 0, "80", "m"); tick(1, 40); CHECK(vis[1], "shown"); g_deaf = 1; g_have = 0; tick(0, 2); CHECK(g_hud_left && g_hud_ack, "clear unanswered");
    CONNECT(); { int b = g_sent; tick(1, 1); CHECK(g_hud_left && g_sent > b, "Connect: clear sent again"); g_deaf = 0; tick(1, 40); CHECK(!g_hud_left && blank(), "then accepted"); }
    CONNECT(); set(HP_ROUND, 0, 12, 90, "80", "m"); tick(1, 30); CHECK(vis[1], "shown again");
    /* refusals: taken away once, then off */
    g_hud_refused = 3; tick(1, 1); CHECK(blank(), "refused: cleared"); { int b = g_sent; tick(1, 3); CHECK(g_sent == b && g_hud_off, "refused: off"); }
    CONNECT(); tick(1, 4); CHECK(vis[1], "next Connect");
    /* a command fails: the old arrow is taken away 3 s later, then off; an endless failure ends in one minute */
    set(HP_TURN, 0, 0, 0, "50", "m"); g_fail = 1; tick(1, 1); CHECK(vis[1], "still there"); tick(1, 14); CHECK(blank() && g_hud_off && !g_hud_left, "failed: cleared, off");
    CONNECT(); tick(1, 4); CHECK(vis[1], "drawn"); g_fail = 1000; set(HP_TURN, 1, 0, 0, "40", "m"); tick(1, 300); CHECK(g_hud_off && g_fail == 980, "gives up, %d tries", 1000 - g_fail); g_fail = 0;
    g_have = 0; CONNECT(); CHECK(vis[1], "left over"); tick(1, 14); CHECK(blank(), "next Connect takes the leftover away");
    /* connection lost with our arrow on, guidance ends meanwhile: cleared when it is back; still guided: drawn again complete */
    set(HP_TURN, 1, 0, 0, "40", "m"); tick(1, 4); g_conn = 0; tick(1, 2); g_have = 0; tick(1, 2); CHECK(vis[1], "no connection"); g_conn = 1; tick(1, 14); CHECK(blank(), "cleared after reconnect");
    set(HP_TURN, 1, 0, 0, "40", "m"); tick(1, 4); g_conn = 0; tick(1, 2); vis[1] = 0; g_conn = 1; tick(1, 16); CHECK(vis[1] && !strcmp(text[3], "40 m"), "drawn after reconnect");
    /* BMW state no longer known: ours goes; BMW guiding: nothing is sent, not even a clear */
    rg(0, 0); tick(1, 1); CHECK(blank(), "BMW state unknown: cleared"); { int b = g_sent; tick(1, 5); CHECK(g_sent == b, "unknown: quiet"); }
    rg(1, 0); tick(1, 4); CHECK(vis[1], "known again"); rg(1, 1); { int b = g_sent; tick(1, 2); g_have = 0; tick(0, 3); CHECK(g_sent == b && !g_hud_left, "BMW's now"); } rg(1, 0);
    /* test send: one frame per Connect, standing only, away after 6 s or when the car moves or BMW starts */
    g_hud_send = 3; set(HP_STRAIGHT, 0, 0, 0, "123", "m"); rg(1, 0); g_stand = 0; CONNECT();
    { int b = g_sent; tick(1, 20); CHECK(g_sent == b, "test: moving"); }
    g_stand = 1; tick(1, 16); CHECK(vis[1] && !strcmp(text[3], "123 m"), "test: shown"); tick(1, 18); CHECK(vis[1], "test: still there");
    tick(1, 4); CHECK(blank(), "test: away after 6 s"); { int b = g_sent; tick(1, 100); CHECK(g_sent == b && g_hud_off, "test: once per Connect"); }
    CONNECT(); tick(1, 3); CHECK(vis[1], "test: next Connect"); g_stand = 0; tick(1, 1); CHECK(blank(), "test: car moves"); g_stand = 1; tick(1, 9); CHECK(blank(), "test: not again");
    CONNECT(); tick(1, 3); CHECK(vis[1], "test: third"); tick(0, 1); CHECK(blank(), "test: AA left");
    CONNECT(); tick(1, 3); CHECK(vis[1], "test: fourth"); rg(1, 1); { int b = g_sent; tick(1, 3); rg(1, 0); tick(1, 30); CHECK(g_sent == b && g_hud_off, "test: BMW started"); }
    if (g_bad) { printf("HUD SEND: %d FAILED\n", g_bad); return 1; }
    printf("HUD SEND OK (%d commands)\n", g_sent); return 0;
}
'''
connect = cut('    g_hud_send = hud_send_cfg();', '   /* ack:').replace('g_hud_send = hud_send_cfg();', '').strip()   # what Connect resets
state = ''.join(l + '\n' for l in src.split('\n') if re.match(r'static (volatile )?(int|unsigned) g_hud_(left|ack)', l))
part = cut('static void hud_say(int why)', 'static int hud_code_ok()') + cut('static void hud_drop(int why)', '/* Poll thread, once per Connect')
test = test.replace('@CONNECT@', connect)
# sending is only reachable from the one tick, whose first statement needs the "send" word
assert src.count('hud_send_cmd(') == 2 and src.count('hud_send_tick(') == 3 and src.count('hud_hook()') == 2
assert re.search(r"static void hud_send_tick\(int playing\) \{\n    if \(!g_hud_send \|\| ", src)
assert src.count('if (g_hud_send && g_e61) hud_areas_read(') == 1 and src.count('hud_areas_read(') == 2
if __name__ == '__main__':
  with tempfile.TemporaryDirectory() as t:
    open(t + '/t.cpp', 'w').write(test.replace('@CUT@', part).replace('@STATE@', state))
    subprocess.check_call(['g++', '-std=gnu++11', '-Wall', '-Wextra', '-Wno-unused-function', '-fsanitize=address,undefined', '-fno-sanitize=alignment', '-I' + R + '/src/plugin', '-o', t + '/t', t + '/t.cpp'])
    sys.exit(subprocess.call([t + '/t']))
