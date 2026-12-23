/* hud_send.h - AA guidance -> factory HUD of the E61 (HUD_Terminal, FBlock 0x82): areas, pictures, command bytes.
 * Pure code, no HmiMain calls (those are in AAPlugin.cpp "hud-send"); host test: tools/open/test/hud_send_host_test.py.
 *
 * Own code, written from facts, no GPL source copied. Where the facts come from (docs/HUD-0947B.md):
 *  [P] docs/PROTOCOL.md of Pedro98XX/bmw-cic-hud-carplay: command payloads, 12-byte header with subtype 1, op 6, two
 *      alternating picture buffers, colour 2, seen working by its authors on an E60 LCI (build 1121A);
 *  [H] our disassembly of HmiMain B1003-500-0947B; [C] our disassembly of CicHighEceUsaSecond 4.6.11.
 * Payloads (all big-endian) [P]: 204 area on|off - 20E old new - 210 area 00 UTF-16 0000 - 21B area colour -
 *  21D area item 03 n n*(x,y), convex - 220 area (empty it). */
#ifndef AAP_HUD_SEND_H
#define AAP_HUD_SEND_H

struct HudFp { unsigned long at; unsigned len, fnv; };
enum { HF_TERM, HF_MAKE, HF_CREATE, HF_ADD16, HF_ADD8, HF_SEND, HF_MSG_END, HF_INCOMING, HF_NAV, HF_GATE, HF_CH_OPEN, HF_CH_WRITE,
       HF_UNKNOWN, HF_SINK, HF_VALID, HF_N };
/* [H] HmiMain 0947B; checked against the image by hud_send_host_test.py and against the running code before any call */
static const HudFp kHudFp[HF_N] = {
    {0x08a473f0UL, 0x3a, 0xf3ddadc0u},   /* CPxyHUD_Terminal* getInstance(inst) */
    {0x08a71770UL, 0x2a, 0x8bc69e75u},   /* message ctor (called by create) */
    {0x08a6d494UL, 0x128, 0xe5b9368bu},  /* int create(fn, Msg** out, u8 op): allocates and addresses */
    {0x08a70e70UL, 0x74, 0x4a2e34fdu},   /* int add16(msg, v, min, max) */
    {0x08a70d10UL, 0x74, 0x74ad2b60u},   /* int add8(msg, v, min, max) */
    {0x08a6d5bcUL, 0xe0, 0x3d4b013fu},   /* int send(fn, msg): also destroys and frees msg */
    {0x08299764UL, 0x14, 0x0532397bu},   /* message dtor */
    {0x08a69230UL, 0xcc, 0xf7c0cbeau},   /* reply dispatch: msg in r8 when it calls vtable entry 11 */
    {0x0898a85cUL, 0x3a, 0xc10c1b1eu},   /* CPxyNavigation* getInstance(inst) */
    {0x08a5bd4cUL, 0x3ac, 0x9202ccb9u},  /* CSvcPlatformHB::sendMessageToPlatform */
    {0x08a5aa60UL, 0x52, 0xd9eec5fau},   /* int channel isOpen(ch) */
    {0x08a5aabcUL, 0x90, 0x0e9fcb70u},   /* int channel write(ch, data, len) */
    {0x08a603ccUL, 0x8c, 0xaa2557bau},   /* CPxyHUD_Terminal vtable entry 11: is this function known? */
    {0x08a692fcUL, 0x50, 0x3fb97936u},   /* CSvcBase: message to the sink (called by send) */
    {0x08a6cf90UL, 0x10, 0xecff3ccbu},   /* property valid? */
};
enum { HUD_VT_TERM = 0x08d3a194, HUD_SLOT_UNKNOWN = 0x08d3a1b8, HUD_SLOT_GATE = 0x08d3b994,   /* [H] vptr, two vtable slots */
       HUD_PX_SINK = 52, HUD_PX_DEVICE = 56, HUD_PX_BLOCK = 58, HUD_PX_STATE = 88,            /* [H] CSvcBase */
       HUD_PX_SELECTION = 0x6c0, HUD_VT_SELECTION = 0x08d3a138,                              /* [H] function object used to address */
       HUD_HB_CHANNEL = 0xa8c, HUD_RET_UNKNOWN = 0x08a6928c,                                 /* [H] */
       HUD_CAR_DEVICE = 0x0101 };                /* this car: its only registry entry for block 0x82, instance 0 (22.12.2026) */
/* [H] CHmiSpeedServer (static object, onCarSpeed 0x0878d4f4 / onCarSpeed2 0x0878d64c): +24 CPxyVehicle; which of the two
 * speeds is used depends on the coding, value u16 at +124, 0 = standing */
enum { HUD_SPEEDSRV = 0x08dc80ac, HUD_VT_SPEEDSRV = 0x08d010e0, HUD_CARSPEED = 0xbd4, HUD_VT_CARSPEED = 0x08d38d90,
       HUD_CARSPEED2 = 0x1be0, HUD_VT_CARSPEED2 = 0x08d38554 };
static unsigned hud_fnv(const unsigned char* p, unsigned n) {
    unsigned h = 2166136261u;
    for (unsigned i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

/* ---- BMW's renderer object (CPRgsHUDRenderer) in CicHighEceUsaSecond [C]: ctor 0x088f9434, new(0xd68) at 0x08059d9e,
 * kind from getCoding 0x088f2a52, areas stored by onCreateInstanceRESULTACK 0x088f73a8 ---- */
enum { HUDC_CODE = 0x088f73a8, HUDR_SIZE = 0xd68, HUDR_VP0 = 0x09913850, HUDR_VP20 = 0x099139c4, HUDR_VP72 = 0x099139f0,
       HUDR_KIND = 0xb20, HUDR_FRAME = 0xb40, HUDR_ROAD = 0xb44, HUDR_DIST = 0xb48, HUDR_UNIT = 0xb4c,
       HUDR_ICON1 = 0xb50, HUDR_ICON2 = 0xb54 };
static const unsigned char kHudcCode[16] = {0x86,0x2f,0x53,0x68,0x96,0x2f,0xa6,0x2f,0x63,0x6a,0xb6,0x2f,0x43,0x6b,0xc6,0x2f};
struct HudAreas { unsigned char frame, road, dist, a, b; };
static unsigned hud_w(const unsigned char* p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
static int hud_is_renderer(const unsigned char* o) {
    return hud_w(o) == HUDR_VP0 && hud_w(o + 20) == HUDR_VP20 && hud_w(o + 72) == HUDR_VP72;
}
/* 1 = *to filled. Only kind 1 ("Rueko mit HUD", this car's coding): there distance and unit are one text [P].
 * Only the numbers 1..5 read from this car on 22.12.2026: anything else = not the display we know, send nothing. */
static int hud_areas_from(const unsigned char* o, HudAreas* to) {
    static const short at[5] = {HUDR_FRAME, HUDR_ROAD, HUDR_DIST, HUDR_ICON1, HUDR_ICON2};
    unsigned v[5];
    if (!hud_is_renderer(o) || o[HUDR_KIND] != 1) return 0;
    for (int i = 0; i < 5; ++i) {
        v[i] = hud_w(o + at[i]);
        if (v[i] != (unsigned)i + 1) return 0;
    }
    to->frame = (unsigned char)v[0]; to->road = (unsigned char)v[1]; to->dist = (unsigned char)v[2];
    to->a = (unsigned char)v[3]; to->b = (unsigned char)v[4];
    return 1;
}

/* `pidin -p <pid> mem`: 1 = complete enough and no hardware (/dev/mem) mapped below 20000000, where we search. Same rule
 * as hud-peek/update.sh, which ran in the car: every such line must read "@xxxxxxxx " with a first digit 2..f. */
static int hud_maps_safe(const char* t, int n) {
    int lines = 0;
    for (int i = 0; i < n; ++i) {
        const char* k = "dev/mem"; int j = 0;
        if (t[i] == '\n') ++lines;
        while (k[j] && i + j < n && t[i + j] == k[j]) ++j;
        if (k[j]) continue;
        while (i < n && t[i] != '@' && t[i] != '\n') ++i;
        if (i + 9 >= n || t[i] != '@' || !((t[i + 1] >= '2' && t[i + 1] <= '9') || (t[i + 1] >= 'a' && t[i + 1] <= 'f'))) return 0;
        for (j = 2; j < 9; ++j) if (!((t[i + j] >= '0' && t[i + j] <= '9') || (t[i + j] >= 'a' && t[i + j] <= 'f'))) return 0;
        if (t[i + 9] != ' ') return 0;
    }
    return lines > 5;
}

/* ---- commands ---- */
enum { HUD_DATA_MAX = 40, HUD_HEAD = 12, HUD_QMAX = 40 };
struct HudCmd { unsigned short fkt; unsigned char len, d[HUD_DATA_MAX]; };
struct HudQ { int n, at, bad, ack, one, one_n; HudCmd c[HUD_QMAX]; };     /* bad: something did not fit, the queue must not be sent;
    one: from this index on, <one_n> commands belong in one tick: new arrow with its own distance and exit number;
    ack: the last <ack> commands go in a tick of their own and the HUD must accept them */
static HudCmd* hq_new(HudQ* q, unsigned fkt, unsigned area) {
    static HudCmd sink;
    HudCmd* c = &sink;
    if (q->n < HUD_QMAX) c = &q->c[q->n++]; else q->bad = 1;
    c->fkt = (unsigned short)fkt; c->len = 2; c->d[0] = 0; c->d[1] = (unsigned char)area;
    return c;
}
static void hq_8(HudQ* q, HudCmd* c, int v) { if (c->len < HUD_DATA_MAX) c->d[c->len++] = (unsigned char)v; else q->bad = 1; }
static void hq_16(HudQ* q, HudCmd* c, int v) { hq_8(q, c, v >> 8 & 255); hq_8(q, c, v & 255); }
static void hq_show(HudQ* q, unsigned area, int on) { hq_8(q, hq_new(q, 0x204, area), on); }
static void hq_empty(HudQ* q, unsigned area) { hq_new(q, 0x220, area); }
static void hq_text(HudQ* q, unsigned area, const char* s) {   /* ASCII only: digits, '.', unit */
    HudCmd* c = hq_new(q, 0x210, area);
    hq_8(q, c, 0);
    while (*s) hq_16(q, c, (unsigned char)*s++);
    hq_16(q, c, 0);
}
/* our drawing commands as the gate hook sees them: nothing in HmiMain itself sends these [H: CFktIDs of the proxy] */
static int hud_ours(unsigned block, unsigned fkt, unsigned op) {
    return block == 0x82 && op == 6 && (fkt == 0x204 || fkt == 0x20e || fkt == 0x210 || fkt == 0x21b || fkt == 0x21d || fkt == 0x220);
}
/* header as HmiMain's gateway builds it [H 0x08a5bd4c], but subtype 1: else CicHigh replaces the area by a handle of its
 * own (MTPMgr::processEvent 0x0824adae [C]) */
static unsigned hud_wire(unsigned char* o, unsigned device, unsigned inst, unsigned fkt, const unsigned char* d, unsigned len) {
    if (!d || len < 2 || len > HUD_DATA_MAX) return 0;
    unsigned all = HUD_HEAD + len;
    const unsigned h[HUD_HEAD] = {all >> 8, all, 2, 1, device >> 8, device, 0x82, inst, fkt >> 8, fkt, 6, 1};
    for (unsigned i = 0; i < HUD_HEAD; ++i) o[i] = (unsigned char)h[i];
    for (unsigned i = 0; i < len; ++i) o[HUD_HEAD + i] = d[i];
    return all;
}

/* ---- pictures: convex pieces on the 126x126 drawing (size set at 0x0890526a [C]); origin = its middle, y down ---- */
enum { HUD_MID = 63, HUD_HALF = 31 };
enum { HP_NONE = 0, HP_STRAIGHT, HP_SLIGHT, HP_TURN, HP_SHARP, HP_UTURN, HP_ROUND, HP_DEST, HP_START };   /* = HI_* of aa_hud.h */
struct HudFrame { int icon, left, exitno, angle; char dist[12], unit[4]; };
struct HudPen { HudQ* q; unsigned area; int item, mirror; };
static int hud_sin(int deg) {                             /* x1024, 15-degree steps */
    static const short s[7] = {0, 265, 512, 724, 887, 989, 1024};
    deg = (deg % 360 + 360) % 360;
    int k = deg % 180 / 15, v = k <= 6 ? s[k] : s[12 - k];
    return deg < 180 ? v : -v;
}
static int hud_round(int v) { return (v + (v < 0 ? -512 : 512)) / 1024; }
/* piece along heading deg (clockwise, 0 = up) from (x,y): from..to, half width w0 at the start and w1 at the end (0 = tip) */
static void pen_piece(HudPen* p, int x, int y, int deg, int from, int to, int w0, int w1) {
    int s = hud_sin(deg), c = hud_sin(deg + 90), n = w1 ? 4 : 3;
    const int al[4] = {from, from, to, to}, sd[4] = {w0, -w0, -w1, w1};
    HudCmd* m = hq_new(p->q, 0x21d, p->area);
    hq_16(p->q, m, ++p->item); hq_8(p->q, m, 3); hq_8(p->q, m, n);
    for (int i = 0; i < n; ++i) {
        int px = x + hud_round(al[i] * s + sd[i] * c), py = y + hud_round(sd[i] * s - al[i] * c);
        px = px < -HUD_HALF ? -HUD_HALF : px > HUD_HALF ? HUD_HALF : px;
        py = py < -HUD_HALF ? -HUD_HALF : py > HUD_HALF ? HUD_HALF : py;
        hq_16(p->q, m, HUD_MID + (p->mirror ? -px : px)); hq_16(p->q, m, HUD_MID + py);
    }
}
static void pen_ring(HudPen* p, int x, int y, int in, int out) {   /* 8 pieces */
    for (int a = 0; a < 360; a += 45) {
        const int r[4] = {in, out, out, in}, d[4] = {a, a, a + 45, a + 45};
        HudCmd* m = hq_new(p->q, 0x21d, p->area);
        hq_16(p->q, m, ++p->item); hq_8(p->q, m, 3); hq_8(p->q, m, 4);
        for (int i = 0; i < 4; ++i) {
            hq_16(p->q, m, HUD_MID + x + hud_round(r[i] * hud_sin(d[i])));
            hq_16(p->q, m, HUD_MID + y - hud_round(r[i] * hud_sin(d[i] + 90)));
        }
    }
}
static void hud_picture(HudQ* q, unsigned area, const HudFrame* f) {
    HudPen p = {q, area, 0, f->left};
    int deg;
    switch (f->icon) {
    case HP_STRAIGHT: pen_piece(&p, 0, 31, 0, 0, 38, 5, 5); pen_piece(&p, 0, 31, 0, 36, 62, 15, 0); break;
    case HP_SLIGHT: case HP_TURN: case HP_SHARP: {
        int y = f->icon == HP_SHARP ? -12 : 4, x = f->icon == HP_SLIGHT ? -6 : -10;
        deg = f->icon == HP_SLIGHT ? 45 : f->icon == HP_TURN ? 90 : 135;
        pen_piece(&p, x, 31, 0, 0, 31 - y, 5, 5);         /* stem, then the way out (starts a bit before: closes the corner) */
        pen_piece(&p, x, y, deg, -5, 22, 5, 5); pen_piece(&p, x, y, deg, 20, 41, 14, 0); break;
    }
    case HP_UTURN:                                         /* drawn to the right, mirrored for left */
        pen_piece(&p, -12, 31, 0, 0, 50, 5, 5); pen_piece(&p, -17, -19, 90, 0, 34, 5, 5);
        pen_piece(&p, 12, -19, 180, 0, 25, 5, 5); pen_piece(&p, 12, -19, 180, 23, 45, 14, 0); break;
    case HP_ROUND:                                         /* angle: degrees from the entry, 90 first exit, 180 ahead, 0 unknown = no exit drawn */
        pen_ring(&p, 0, 0, 8, 13); pen_piece(&p, 0, 31, 0, 0, 19, 4, 4);
        if (!f->angle) break;
        deg = (180 - f->angle + 720 + 7) / 15 * 15;
        pen_piece(&p, 0, 0, deg, 12, 20, 4, 4); pen_piece(&p, 0, 0, deg, 18, 31, 10, 0); break;
    case HP_DEST: pen_ring(&p, 0, 0, 20, 27); pen_piece(&p, 0, 0, 0, -9, 9, 9, 9); break;
    case HP_START: pen_piece(&p, 0, 0, 0, -9, 9, 9, 9); break;   /* route starts: a block, no direction */
    }
}

/* ---- what is on the display -> commands ---- */
/* At rest our arrow is in area a (4) and b (5) is empty: when BMW guidance starts, BMW switches 4 off and 5 on without clearing
 * them [CicHigh setRouteGuideState 088f3a40], so nothing of ours stays (review F2). b is used only while a is redrawn. */
struct HudState { int shown; HudFrame f; };
static void hud_draw(HudQ* q, unsigned area, const HudFrame* f) { hq_empty(q, area); hq_8(q, hq_new(q, 0x21b, area), 2); hud_picture(q, area, f); }
static void hud_switch(HudQ* q, unsigned from, unsigned to) { hq_16(q, hq_new(q, 0x20e, from), (int)to); }
static int hud_eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
/* queue the commands from the shown state to frame f; f = 0: take everything of ours away */
static void hud_update(HudQ* q, HudState* s, const HudAreas* ar, const HudFrame* f) {
    int first = !s->shown;
    int pic = first || !f || f->icon != s->f.icon || f->left != s->f.left || f->angle != s->f.angle;
    q->n = q->at = q->bad = q->ack = q->one_n = 0;
    if (!f) {
        if (first) return;
        hq_empty(q, ar->a); hq_empty(q, ar->b); hq_text(q, ar->dist, ""); hq_text(q, ar->road, ""); hq_show(q, ar->frame, 0);
        q->ack = q->n; s->shown = 0;
        return;
    }
    if (first) {
        hq_empty(q, ar->a); hq_empty(q, ar->b); hq_text(q, ar->dist, ""); hq_text(q, ar->road, "");   /* nothing stale of others */
        hq_show(q, ar->a, 0); hq_show(q, ar->b, 0); hq_show(q, ar->dist, 1); hq_show(q, ar->road, 1);
        hud_draw(q, ar->a, f); hq_show(q, ar->a, 1);
        s->shown = 1;
    } else if (pic) { hud_draw(q, ar->b, f); hud_switch(q, ar->a, ar->b); }
    q->one = q->n - 1;
    if (first || !hud_eq(f->dist, s->f.dist) || !hud_eq(f->unit, s->f.unit)) {
        char t[17]; int n = 0;
        for (const char* p = f->dist; *p && n < 11; ++p) t[n++] = *p;
        if (n && f->unit[0]) t[n++] = ' ';
        for (const char* p = f->unit; n && *p && n < 16; ++p) t[n++] = *p;
        t[n] = 0; hq_text(q, ar->dist, t);
    }
    if (first || f->exitno != s->f.exitno) {               /* roundabout exit number, in the street's place */
        char t[3] = {0, 0, 0}; int e = f->exitno;
        if (e > 0 && e < 100) { if (e > 9) { t[0] = (char)('0' + e / 10); t[1] = (char)('0' + e % 10); } else t[0] = (char)('0' + e); }
        hq_text(q, ar->road, t);
    }
    if (pic && !first) q->one_n = q->n - q->one;
    if (first) hq_show(q, ar->frame, 1);                   /* after the rest: the frame appears complete */
    else if (pic) { hud_draw(q, ar->a, f); hud_switch(q, ar->b, ar->a); }
    if (pic) { hq_empty(q, ar->b); q->ack = 1; }
    s->f = *f;
}
#endif
