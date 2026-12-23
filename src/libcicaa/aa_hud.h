/* aa_hud.h - hud-draw rc1: Android Auto turn-by-turn -> E61 HUD, DRY RUN (nothing is sent).
 * Included by aa_core.c after aa_nav.h. Docs: docs/HUD-DRAW-RC1.md, HUD-DRAW-RC2.md, HUD-MOST-RE.md. rc2: unchanged (still dry run).
 *
 * OPT-IN: hud.txt (AAP_DIR, read at every phone connection, like nav.txt / mic.txt).
 *   absent / "off" / anything else  -> g_hud = 0: every hook returns at once, nothing logged,
 *                                      the service discovery and all nav logging are unchanged.
 *   "test"  static test frame (straight arrow + "123" "m"), logged 1 s after the session starts
 *           and then every 30 s while AA is projected; no phone data needed.
 *   "on"    maps the phone's NavigationStatus channel (TURN_EVENT 0x8004, DISTANCE_EVENT
 *           0x8005, STATUS 0x8003) to a HUD frame: arrow / roundabout+exit / distance+unit.
 *   options: fg=any  keep the frame while the CIC screen is shown (default: clear when AA
 *                    leaves the foreground, as requested for rc1)
 *            gap=N   minimum ms between two frame log lines (300..10000, default 1000)
 *            send     hud-send: hand the frame to the plugin (cicaa_hud()), which draws it on the HUD
 *                    (AAPlugin.cpp "hud-send"); without this word nothing is sent, as before
 * "test" and "on" also declare channel 8 (ENUM, 500 ms) when nav.txt is not "on", because the
 * frame needs the phone's events; with nav.txt "on" the discovery is exactly nav.txt's.
 *
 * WHY DRY RUN: the HUD_Terminal FBlock (0x82) and its function ids are proven from the firmware
 * (docs/HUD-MOST-RE.md), but neither the payload byte layout nor a safe way for HmiMain/libcicaa
 * to put a raw MOST telegram on the bus is proven. Per project rule no writer is invented:
 * every frame is LOGGED as the list of HUD_Terminal operations a writer would send
 * ("HUD dry ..."), together with the vector arrow (64x64 icon space) it would draw. Nothing
 * reaches the phone, MOST, CAN or the HUD. */
#include <pthread.h>
#define AAP_HUD_TXT AAP_DIR "/hud.txt"
static unsigned long long mono_us(void);          /* aa_core.c */
static volatile int g_proj;                       /* aa_core.c: 1 AA projected, 0 CIC screen */
enum { HUD_OFF = 0, HUD_TEST = 1, HUD_ON = 2 };
static int g_hud, g_hud_fgany, g_hud_gap = 1000, g_hud_navforced, g_hud_send;
/* HUD_Terminal (FBlock 0x82) function ids, CicHighEceUsaSecond 4.6.11 (docs/HUD-MOST-RE.md) */
enum { HUDF_CREATE = 0x200, HUDF_VIS = 0x204, HUDF_TEXT = 0x210, HUDF_FILL = 0x21b,
       HUDF_POLY = 0x21d, HUDF_CIRCLE = 0x21e };
enum { HI_NONE = 0, HI_STRAIGHT, HI_SLIGHT, HI_TURN, HI_SHARP, HI_UTURN, HI_ROUND, HI_DEST, HI_START, HI_N };
static const char *const kHudIcon[HI_N] = {"none", "straight", "slight", "turn", "sharp", "uturn", "roundabout", "destination", "start"};
typedef struct {
    int icon, left, exitno, angle;       /* left: 1 = mirror (left turn / clockwise roundabout) */
    char dist[12], unit[4];              /* "260" "m", "1.5" "km"; dist[0] = 0: no distance */
} hud_frame_t;
static hud_frame_t g_hf, g_hf_turn, g_hf_shown;   /* current (turn AND its distance) / turn waiting for its distance / last logged */
static int g_hf_have, g_hf_visible, g_hud_navst = -1;
static unsigned long long g_hud_t0, g_hud_last;
static unsigned g_hud_frames, g_hud_supp, g_hud_clears;

/* hud-send: the frame for the plugin; written by the AA thread, read by the HMI thread */
static pthread_mutex_t g_hudmu = PTHREAD_MUTEX_INITIALIZER;
static hud_frame_t g_hud_out;
static unsigned long long g_hud_out_t, g_hud_rx;   /* time of g_hud_out's data (0 = nothing to show) / last distance event */
enum { HUD_STALE_US = 10000000 };                  /* Google repeats the distance every second, Waze every 1..5 s (car log 20261222a) */
static void hud_give(const hud_frame_t *f, unsigned long long t)
{
    if (!g_hud_send) return;
    pthread_mutex_lock(&g_hudmu);
    if (f) g_hud_out = *f;
    g_hud_out_t = f ? t : 0;
    pthread_mutex_unlock(&g_hudmu);
}
/* plugin: v = icon (HI_*), left, roundabout exit, angle; 0 = nothing to show, no "send" in hud.txt, or older than 10 s */
int cicaa_hud(int *v, char *dist, char *unit)
{
    int ok;
    pthread_mutex_lock(&g_hudmu);
    ok = g_hud_out_t && mono_us() - g_hud_out_t < HUD_STALE_US;
    if (ok) {
        v[0] = g_hud_out.icon; v[1] = g_hud_out.left; v[2] = g_hud_out.exitno; v[3] = g_hud_out.angle;
        memcpy(dist, g_hud_out.dist, sizeof g_hud_out.dist); memcpy(unit, g_hud_out.unit, sizeof g_hud_out.unit);
    }
    pthread_mutex_unlock(&g_hudmu);
    return ok;
}

static void hud_cfg(aa_t *a)
{
    char b[96];
    const char *p = b;
    g_hud = 0; g_hud_navforced = 0; g_hf_have = 0; g_hf_visible = 0; g_hud_navst = -1;
    g_hud_frames = g_hud_supp = g_hud_clears = 0; g_hud_t0 = 0; g_hud_last = 0;
    memset(&g_hf, 0, sizeof g_hf); memset(&g_hf_turn, 0, sizeof g_hf_turn); memset(&g_hf_shown, 0, sizeof g_hf_shown);
    hud_give(0, 0); g_hud_send = 0; g_hud_rx = 0;
    if (!read_small(AAP_HUD_TXT, b, sizeof b)) return;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (p[0] == 't' && p[1] == 'e' && p[2] == 's' && p[3] == 't') g_hud = HUD_TEST;   /* no new libc import */
    else if (p[0] == 'o' && p[1] == 'n' && (p[2] == 0 || p[2] == ' ' || p[2] == '\t' || p[2] == '\r' || p[2] == '\n')) g_hud = HUD_ON;
    else return;                                   /* off / default / unknown = nothing */
    g_hud_fgany = strstr(p, "fg=any") != 0;
    g_hud_send = strstr(p, " send") != 0;
    g_hud_gap = nav_num(p, "gap=", 300, 10000, 1000);
    if (!g_nav_on) {                               /* events needed: declare channel 8 (ENUM) */
        g_nav_on = 1; g_nav_img = 0; g_nav_ms = 500; g_nav_w = 64; g_nav_h = 64; g_nav_type = -1;
        g_hud_navforced = 1;
    }
    a->lg("HUD cfg: %s fg=%s gap=%d ms, channel 8 %s; %s",
          g_hud == HUD_TEST ? "test" : "on", g_hud_fgany ? "any" : "AA-only", g_hud_gap,
          g_hud_navforced ? "declared by hud.txt (ENUM 500 ms)" : "from nav.txt",
          g_hud_send ? "SEND: frames go to the plugin" : "DRY RUN: nothing is sent to MOST/HUD (no proven send path)");
    a->lg("HUD gate: CIC route guidance state is logged by the plugin (plugin.log \"HUD CIC RG_GuidanceActive=\"), "
          "not by libcicaa; dry run logs anyway");
}

/* ---- vector icons, 64x64, y down; a writer would scale them to the GuideIcon instance ---- */
typedef struct { signed char x, y; } hud_pt_t;
static const hud_pt_t kArrowUp[] = {{26,60},{26,26},{14,26},{32,6},{50,26},{38,26},{38,60}};
static const hud_pt_t kTurnR[]   = {{22,60},{22,24},{42,24},{42,12},{60,30},{42,48},{42,36},{34,36},{34,60}};
static const hud_pt_t kUturnL[]  = {{46,60},{46,14},{16,14},{16,40},{8,40},{22,58},{36,40},{28,40},{28,26},{34,26},{34,60}};
/* fixed-point (x256) cos/sin for every 15 degrees 0..90 */
static const short kCos15[7] = {256, 247, 222, 181, 128, 66, 0};
static int hud_cos(int deg) { deg %= 360; if (deg < 0) deg += 360;
    if (deg <= 90) return kCos15[deg / 15]; if (deg <= 180) return -kCos15[(180 - deg) / 15];
    if (deg <= 270) return -kCos15[(deg - 180) / 15]; return kCos15[(360 - deg) / 15]; }
static int hud_sin(int deg) { return hud_cos(deg - 90); }
static int hud_clamp(int v) { return v < 0 ? 0 : v > 63 ? 63 : v; }
/* rotate a polygon clockwise on screen by deg (15-degree steps) around (cx,cy), optional mirror */
static int hud_xform(const hud_pt_t *in, int n, int deg, int cx, int cy, int mirror, hud_pt_t *out)
{
    int i, c = hud_cos(deg), s = hud_sin(deg);
    for (i = 0; i < n; ++i) {
        int x = in[i].x - cx, y = in[i].y - cy, rx = (x * c - y * s) / 256, ry = (x * s + y * c) / 256;
        rx += cx; ry += cy;
        if (mirror) rx = 64 - rx;
        out[i].x = (signed char)hud_clamp(rx); out[i].y = (signed char)hud_clamp(ry);
    }
    return n;
}
/* the arrow polygon of a frame; roundabout: exit arrow (the ring is a circle op) */
static int hud_poly(const hud_frame_t *f, hud_pt_t *o)
{
    int i, n;
    switch (f->icon) {
    case HI_STRAIGHT: case HI_DEST: return hud_xform(kArrowUp, 7, 0, 32, 40, 0, o);
    case HI_SLIGHT:   return hud_xform(kArrowUp, 7, 45, 32, 44, f->left, o);
    case HI_SHARP:    return hud_xform(kArrowUp, 7, 135, 32, 36, f->left, o);
    case HI_TURN:     n = 9; for (i = 0; i < n; ++i) { o[i] = kTurnR[i]; if (f->left) o[i].x = (signed char)(64 - o[i].x); } return n;
    case HI_UTURN:    n = 11; for (i = 0; i < n; ++i) { o[i] = kUturnL[i]; if (!f->left) o[i].x = (signed char)(64 - o[i].x); } return n;
    case HI_ROUND: {  /* small arrow from the ring (centre 32,30 r 12) towards the exit;
                         angle = degrees counter-clockwise from the entry (bottom): 90 right, 180 ahead */
        if (!f->angle) return 0;              /* exit direction unknown: ring only */
        static const hud_pt_t kSmall[] = {{29,30},{29,14},{24,14},{32,4},{40,14},{35,14},{35,30}};
        return hud_xform(kSmall, 7, 180 - f->angle, 32, 30, f->left, o);
    }
    default: return 0;
    }
}
static unsigned hud_sum(const hud_pt_t *p, int n)
{
    unsigned s = 0x811c9dc5U; int i;
    for (i = 0; i < n; ++i) { s = (s ^ (unsigned char)p[i].x) * 16777619U; s = (s ^ (unsigned char)p[i].y) * 16777619U; }
    return s;
}

/* AA NextTurnEnum (aasdk/openauto) -> icon; side 1 left, 2 right, 3 unspecified. What does not say clearly where to go gets no
 * arrow. Seen from Google and Waze in car log 20261222a: 1..8, 10..14, 19; roundabouts always with side 2 (also exits to the
 * left), so side = direction of travel in the ring; 12 and Waze's 11/13 without an angle. */
static void hud_map_turn(hud_frame_t *f, unsigned long side, unsigned long ev, unsigned long exitno, unsigned long angle)
{
    int lr = side == 1 || side == 2;
    memset(f, 0, sizeof *f);
    switch (ev) {
    case 1: f->icon = HI_START; break;                              /* depart: the phone does not say which way */
    case 2: case 14: f->icon = HI_STRAIGHT; break;                  /* name change, straight */
    case 10: f->icon = lr ? HI_SLIGHT : side == 3 ? HI_STRAIGHT : HI_NONE; break;   /* merge */
    case 3: case 7: case 8: case 9: if (lr) f->icon = HI_SLIGHT; break;   /* slight, on ramp, off ramp, fork */
    case 4: if (lr) f->icon = HI_TURN; break;
    case 5: if (lr) f->icon = HI_SHARP; break;
    case 6: if (lr) f->icon = HI_UTURN; break;
    case 11: case 12: case 13:                                      /* angle 0 = ring without an exit */
        f->icon = HI_ROUND; f->exitno = (int)(exitno < 100 ? exitno : 0); f->angle = (int)(lr && angle <= 360 ? angle : 0); break;
    case 19: f->icon = HI_DEST; break;
    default: break;                                                 /* unknown, ferries */
    }
    if (f->icon == HI_STRAIGHT && angle && angle != 180) f->icon = HI_NONE;   /* contradicts itself */
    if (f->icon != HI_NONE && f->icon != HI_STRAIGHT && f->icon != HI_START && f->icon != HI_DEST) f->left = side == 1;
}
/* DISTANCE_EVENT 3 display_distance_e3 + 4 unit (METERS 1, KM 2, KM_P1 3, MILES 4, MILES_P1 5, FEET 6, YARDS 7) */
static void hud_map_dist(hud_frame_t *f, unsigned long e3, unsigned long unit)
{
    static const char *const ku[8] = {"", "m", "km", "km", "mi", "mi", "ft", "yd"};
    unsigned long whole = e3 / 1000, tenth = (e3 % 1000) / 100;
    if (unit < 1 || unit > 7 || whole > 99999) { f->dist[0] = 0; f->unit[0] = 0; return; }
    if (unit == 3 || unit == 5 || (tenth && (unit == 2 || unit == 4))) snprintf   /* Waze sends 1.9 km with unit 2 */(f->dist, sizeof f->dist, "%lu.%lu", whole, tenth);
    else snprintf(f->dist, sizeof f->dist, "%lu", whole);
    snprintf(f->unit, sizeof f->unit, "%s", ku[unit]);
}
/* top-level varint fields of a nav message (fields 1..7) */
static void hud_fields(const unsigned char *b, size_t n, unsigned long *v, int *have)
{
    const unsigned char *p = b, *e = b + n;
    unsigned long key, x;
    while (p < e) {
        if (nav_var(&p, e, &key)) return;
        switch (key & 7) {
        case 0: if (nav_var(&p, e, &x)) return; if ((key >> 3) < 8) { v[key >> 3] = x; have[key >> 3] = 1; } break;
        case 2: if (nav_var(&p, e, &x) || x > (unsigned long)(e - p)) return; p += x; break;
        case 5: if (e - p < 4) return; p += 4; break;
        case 1: if (e - p < 8) return; p += 8; break;
        default: return;
        }
    }
}
/* one log line = the frame + the HUD_Terminal operations a writer would send */
static void hud_emit(aa_t *a, const hud_frame_t *f, const char *why)
{
    hud_pt_t pt[16];
    char o[320];
    int n = hud_poly(f, pt), i, k;
    k = snprintf(o, sizeof o, "HUD dry #%u (%s): %s%s", ++g_hud_frames, why, kHudIcon[f->icon],
                 f->icon == HI_NONE || f->icon == HI_STRAIGHT || f->icon == HI_DEST || f->icon == HI_ROUND ? "" : f->left ? "-left" : "-right");
    if (f->icon == HI_ROUND) k += snprintf(o + k, sizeof o - k, " exit=%d angle=%d %s", f->exitno, f->angle, f->left ? "cw" : "ccw");
    k += snprintf(o + k, sizeof o - k, " dist=\"%s\" unit=\"%s\" | plan 82.%03x vis TopFrame+GuideIcon", f->dist, f->unit, HUDF_VIS);
    if (f->icon == HI_ROUND) k += snprintf(o + k, sizeof o - k, ", 82.%03x circle(32,30,r12,lw4)", HUDF_CIRCLE);
    if (n) k += snprintf(o + k, sizeof o - k, ", 82.%03x poly GuideIcon %d pts sum=%08x", HUDF_POLY, n, hud_sum(pt, n));
    if (f->icon == HI_ROUND && f->exitno) k += snprintf(o + k, sizeof o - k, ", 82.%03x text ComingStreet \"%d\"", HUDF_TEXT, f->exitno);
    if (f->dist[0]) k += snprintf(o + k, sizeof o - k, ", 82.%03x text Distance+Unit", HUDF_TEXT);
    snprintf(o + k, sizeof o - k, "%s", g_hud_send ? " [to the plugin]" : " [NOT SENT]");
    a->lg("%s", o);
    if (n && (g_hud_frames <= 3 || f->icon != g_hf_shown.icon || f->left != g_hf_shown.left || f->angle != g_hf_shown.angle)) {
        k = snprintf(o, sizeof o, "HUD dry poly:");
        for (i = 0; i < n && k + 9 < (int)sizeof o; ++i) k += snprintf(o + k, sizeof o - k, " %d,%d", pt[i].x, pt[i].y);
        a->lg("%s", o);
    }
    g_hf_shown = *f; g_hf_visible = 1; g_hud_last = mono_us();
}
static void hud_clear(aa_t *a, const char *why)
{
    if (!g_hf_visible) return;
    g_hf_visible = 0; ++g_hud_clears;
    a->lg("HUD dry clear (%s) | plan 82.%03x hide TopFrame+GuideIcon+texts%s", why, HUDF_VIS, g_hud_send ? " [to the plugin]" : " [NOT SENT]");
}
static int hud_same(const hud_frame_t *x, const hud_frame_t *y)
{
    return x->icon == y->icon && x->left == y->left && x->exitno == y->exitno && x->angle == y->angle &&
           !strcmp(x->dist, y->dist) && !strcmp(x->unit, y->unit);
}
static int hud_shown_now(void) { return g_proj || g_hud_fgany; }
/* channel 8 message (after nav_dispatch logged it) */
static void hud_nav(aa_t *a, int id, const unsigned char *b, size_t n)
{
    unsigned long v[8]; int have[8];
    if (g_hud != HUD_ON) return;
    memset(v, 0, sizeof v); memset(have, 0, sizeof have);
    hud_fields(b, n, v, have);
    if (id == 0x8003) {                                   /* STATUS 1 ACTIVE, 2 INACTIVE, 0 UNAVAILABLE, 3 REROUTING: the old turn is void */
        g_hud_navst = have[1] ? (int)v[1] : 0;
        if (g_hud_navst != 1) { g_hf_have = 0; hud_clear(a, "AA navigation stopped"); }
        return;
    }
    if (g_hud_navst != 1 && g_hud_navst != -1) return;    /* phone said not navigating */
    /* the turn comes first, its distance after it (up to 2 s later with Waze): never a new arrow with the old distance */
    if (id == 0x8004) { hud_map_turn(&g_hf_turn, v[2], v[3], v[5], v[6]); g_hf_have |= 1; return; }
    if (id != 0x8005 || !(g_hf_have & 1)) return;
    g_hf = g_hf_turn; hud_map_dist(&g_hf, have[3] ? v[3] : (unsigned long)-1, v[4]); g_hf_have = 3; g_hud_rx = mono_us();
    if (!hud_shown_now()) return;
    if (g_hf_visible && hud_same(&g_hf, &g_hf_shown)) return;
    if (g_hf_visible && mono_us() - g_hud_last < (unsigned long long)g_hud_gap * 1000ULL) { ++g_hud_supp; return; }
    hud_emit(a, &g_hf, g_hf_visible ? "update" : "show");
}
/* main loop, every poll (2..100 ms) */
static void hud_tick(aa_t *a)
{
    unsigned long long now;
    if (!g_hud) return;
    now = mono_us();
    if (!g_hud_t0) g_hud_t0 = now;
    if (!hud_shown_now()) { hud_give(0, 0); hud_clear(a, "AA left the foreground"); return; }
    if (g_hud == HUD_TEST) {
        if (now - g_hud_t0 < 1000000ULL) return;
        if (g_hud_send) { hud_frame_t t; memset(&t, 0, sizeof t); t.icon = HI_STRAIGHT; strcpy(t.dist, "123"); strcpy(t.unit, "m"); hud_give(&t, now); }
        if (!g_hf_visible || now - g_hud_last >= 30000000ULL) {
            hud_frame_t t;
            memset(&t, 0, sizeof t); t.icon = HI_STRAIGHT; strcpy(t.dist, "123"); strcpy(t.unit, "m");
            hud_emit(a, &t, "test pattern");
        }
        return;
    }
    if (g_hud_send) hud_give(g_hf_have == 3 ? &g_hf : 0, g_hud_rx);
    /* on: AA back in the foreground -> the last frame again (also a pending rate-limited one) */
    if (g_hf_have == 3 &&
        (!g_hf_visible || (!hud_same(&g_hf, &g_hf_shown) && now - g_hud_last >= (unsigned long long)g_hud_gap * 1000ULL)))
        hud_emit(a, &g_hf, g_hf_visible ? "update" : "show");
}
static void hud_end(aa_t *a)
{
    if (!g_hud) return;
    hud_give(0, 0);
    hud_clear(a, "AA disconnected");
    a->lg("HUD dry summary: %u frames, %u clears, %u rate-limited updates (%s)", g_hud_frames, g_hud_clears, g_hud_supp, g_hud_send ? "given to the plugin" : "nothing sent");
    g_hud = 0;
}
