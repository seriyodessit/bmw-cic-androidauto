/* v4.6.2: anamorphic 720x480 Android Auto UI - pure logic, no I/O, host-tested
 * (tools/open/test/anamorph_host_test.c). docs/V4.6.2-ANAMORPH.md, docs/RESOLUTION-RESEARCH.md.
 *
 * anamorph.txt = "wide" | "normal" [dpi] [par=NNNNN]   (absent, "off", anything else = off)
 * The phone is asked for its usual 800x480 H.264 stream with the UI in the top-left 720x480
 * (width margin 80, height margin 0, ui_config margins right 80 / bottom 0) and with
 * VideoConfiguration field 8 pixel_aspect_ratio_e4 = how much wider than tall one stream pixel is
 * shown on the panel. The plugin's geometry comes from geom.txt (the plugin binary is unchanged),
 * so the mode is only switched on when geom.txt crops exactly that UI area (0 0 720 480); the
 * PAR is then derived from geom.txt's destination size, so the phone's squeeze always matches the
 * stretch the CIC really applies:
 *   wide:   geom.txt "0 0 720 480 0 0 1280 480"   -> par 17778 (1280/720)
 *   normal: geom.txt "0 0 720 480 160 0 960 480"  -> par 13333 ( 960/720)
 * Plus a minimal H.264 SPS reader, so cicaa.log shows the stream size the phone really sends. */
#ifndef AAP_ANAMORPH_H
#define AAP_ANAMORPH_H
#include <stddef.h>

enum { ANA_OFF = 0, ANA_WIDE = 1, ANA_NORMAL = 2 };
#define ANA_UI_W        720u     /* UI area in the 800x480 stream: DM642 outputs 720 columns */
#define ANA_UI_H        480u
#define ANA_MARGIN_W    80u      /* 800 - 720 */
#define ANA_DPI_WIDE    213u     /* 1280x480 logical px @213 = 961x360 dp = today's Fullscreen layout size */
#define ANA_DPI_NORMAL  187u     /*  960x480 logical px @187 = 821x411 dp = today's Normal layout size */
#define ANA_PAR_MIN     5000u
#define ANA_PAR_MAX     40000u

typedef struct {
    int mode;            /* ANA_* */
    unsigned dpi;        /* from the file (60..400) or 0 = mode default */
    unsigned par;        /* "par=" override (ANA_PAR_MIN..MAX) or 0 = from geom.txt */
    const char *note;    /* non-fatal remark for the log, or 0 */
} ana_cfg_t;

static int ana_lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
/* word at s (already lower-cased compare), returns length matched or 0 */
static int ana_word(const char *s, const char *w)
{
    int i = 0;
    while (w[i] && ana_lc((unsigned char)s[i]) == w[i]) ++i;
    if (w[i]) return 0;
    if ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9')) return 0;
    return i;
}
static int ana_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ','; }

/* Parse the text of anamorph.txt (NUL-terminated, may be 0 = no file). Returns the mode. */
static int ana_parse(const char *s, ana_cfg_t *c)
{
    int n;
    c->mode = ANA_OFF; c->dpi = 0; c->par = 0; c->note = 0;
    if (!s) return ANA_OFF;
    while (*s && ana_space((unsigned char)*s)) ++s;
    if (!*s) { c->note = "anamorph.txt empty -> off"; return ANA_OFF; }
    if ((n = ana_word(s, "wide"))) c->mode = ANA_WIDE;
    else if ((n = ana_word(s, "normal"))) c->mode = ANA_NORMAL;
    else { c->note = (ana_word(s, "off") || ana_word(s, "default")) ? 0 : "anamorph.txt: first word is not wide/normal -> off"; return ANA_OFF; }
    s += n;
    for (;;) {
        unsigned v = 0; int digits = 0, is_par = 0;
        while (*s && ana_space((unsigned char)*s)) ++s;
        if (!*s) break;
        if (ana_lc((unsigned char)s[0]) == 'p' && ana_lc((unsigned char)s[1]) == 'a' && ana_lc((unsigned char)s[2]) == 'r' && s[3] == '=') { is_par = 1; s += 4; }
        while (*s >= '0' && *s <= '9') { if (v < 1000000u) v = v * 10u + (unsigned)(*s - '0'); ++s; ++digits; }
        if (!digits || (*s && !ana_space((unsigned char)*s))) {          /* junk word: skip it, keep the mode */
            c->note = "anamorph.txt: unknown word ignored";
            while (*s && !ana_space((unsigned char)*s)) ++s;
            continue;
        }
        if (is_par) {
            if (v >= ANA_PAR_MIN && v <= ANA_PAR_MAX) c->par = v; else c->note = "anamorph.txt: par= outside 5000..40000 ignored";
        } else if (!c->dpi) {
            if (v >= 60 && v <= 400) c->dpi = v; else c->note = "anamorph.txt: dpi outside 60..400 ignored";
        } else c->note = "anamorph.txt: extra number ignored";
    }
    return c->mode;
}
static unsigned ana_dpi(const ana_cfg_t *c) { return c->dpi ? c->dpi : c->mode == ANA_WIDE ? ANA_DPI_WIDE : ANA_DPI_NORMAL; }

/* geom.txt numbers, parsed exactly like the plugin's geom_load() (src/plugin/AAPlugin.cpp):
 * digits accumulate, '-' before a number negates it, anything else ends a number. Returns count (<= 8). */
static int ana_geom_parse(const char *b, int t[8])
{
    int k = 0, v = 0, neg = 0, in = 0, i;
    if (!b) return 0;
    for (i = 0; k < 8; ++i) {
        char ch = b[i];
        if (ch >= '0' && ch <= '9') { v = v * 10 + (ch - '0'); in = 1; }
        else if (ch == '-' && !in) neg = 1;
        else if (in) { t[k++] = (short)(neg ? -v : v); v = 0; neg = 0; in = 0; }
        if (!ch) break;
    }
    return k;
}
/* Check the plugin geometry for the anamorphic UI. Returns the PAR (e4) or 0 with *why set. */
static unsigned ana_geom_par(const char *geom_text, int mode, const char **why)
{
    int t[8]; unsigned par;
    *why = 0;
    if (!geom_text) { *why = "geom.txt missing"; return 0; }
    if (ana_geom_parse(geom_text, t) != 8) { *why = "geom.txt has not 8 numbers"; return 0; }
    if (t[0] != 0 || t[1] != 0 || t[2] != (int)ANA_UI_W || t[3] != (int)ANA_UI_H) { *why = "geom.txt does not crop 0 0 720 480"; return 0; }
    if (t[6] < 360 || t[6] > 1280 || t[7] < 240 || t[7] > 480 || t[4] < 0 || t[5] < 0 || t[4] + t[6] > 1280 || t[5] + t[7] > 480) {
        *why = "geom.txt destination not inside 1280x480"; return 0;
    }
    /* stretch x / stretch y = (dw / 720) / (dh / 480), in 1/10000, rounded */
    par = (unsigned)(((unsigned long)t[6] * ANA_UI_H * 10000ul + (unsigned long)t[7] * ANA_UI_W / 2) / ((unsigned long)t[7] * ANA_UI_W));
    if (par < ANA_PAR_MIN || par > ANA_PAR_MAX) { *why = "geom.txt aspect outside par 5000..40000"; return 0; }
    if ((mode == ANA_WIDE && t[6] != 1280) || (mode == ANA_NORMAL && t[6] != 960)) *why = "note: geom.txt width differs from the mode's default (PAR follows geom.txt)";
    return par;
}

/* ---- H.264 SPS: coded size (after cropping) ---- */
typedef struct { const unsigned char *b; unsigned n, pos; int bad; } ana_bits_t;
static unsigned ana_u1(ana_bits_t *r)
{
    unsigned v;
    if (r->pos >= r->n * 8u) { r->bad = 1; return 0; }
    v = (r->b[r->pos >> 3] >> (7 - (r->pos & 7))) & 1u; r->pos++; return v;
}
static unsigned ana_un(ana_bits_t *r, int n) { unsigned v = 0; while (n-- > 0) v = (v << 1) | ana_u1(r); return v; }
static unsigned ana_ue(ana_bits_t *r)
{
    int z = 0;
    while (!ana_u1(r)) { if (r->bad || ++z > 31) { r->bad = 1; return 0; } }
    return ((1u << z) - 1u) + ana_un(r, z);
}
static int ana_se(ana_bits_t *r) { unsigned k = ana_ue(r); return (k & 1) ? (int)((k + 1) / 2) : -(int)(k / 2); }

/* p/n = the SPS NAL payload after the 1-byte NAL header (emulation prevention bytes still in).
 * Returns 0 and the size, -1 if it cannot be read (truncated, scaling matrices: not needed by AA). */
static int ana_sps_size(const unsigned char *p, size_t n, unsigned *w, unsigned *h, unsigned *profile)
{
    unsigned char rb[96]; unsigned m = 0, z = 0, prof, cf = 1, fmo, pw, ph, i, cx, cy;
    ana_bits_t r;
    for (i = 0; i < n && m < sizeof rb; ++i) {           /* drop 00 00 03 emulation bytes */
        if (z >= 2 && p[i] == 3) { z = 0; continue; }
        rb[m++] = p[i]; z = p[i] ? 0 : z + 1;
    }
    r.b = rb; r.n = m; r.pos = 0; r.bad = 0;
    prof = ana_un(&r, 8); ana_un(&r, 16); ana_ue(&r);     /* profile, constraints+level, sps id */
    if (prof == 100 || prof == 110 || prof == 122 || prof == 244 || prof == 44 || prof == 83 ||
        prof == 86 || prof == 118 || prof == 128 || prof == 138 || prof == 139 || prof == 134 || prof == 135) {
        cf = ana_ue(&r); if (cf == 3) ana_u1(&r);
        ana_ue(&r); ana_ue(&r); ana_u1(&r);
        if (ana_u1(&r)) return -1;                         /* seq_scaling_matrix_present */
    }
    ana_ue(&r);                                           /* log2_max_frame_num_minus4 */
    i = ana_ue(&r);                                       /* pic_order_cnt_type */
    if (i == 0) ana_ue(&r);
    else if (i == 1) {
        unsigned k, c; ana_u1(&r); ana_se(&r); ana_se(&r); c = ana_ue(&r);
        if (c > 255) return -1;
        for (k = 0; k < c; ++k) ana_se(&r);
    }
    ana_ue(&r); ana_u1(&r);                               /* max_num_ref_frames, gaps */
    pw = ana_ue(&r) + 1; ph = ana_ue(&r) + 1; fmo = ana_u1(&r);
    if (!fmo) ana_u1(&r);
    ana_u1(&r);                                           /* direct_8x8_inference */
    *w = pw * 16; *h = (2 - fmo) * ph * 16;
    if (ana_u1(&r)) {
        unsigned cl = ana_ue(&r), cr = ana_ue(&r), ct = ana_ue(&r), cb = ana_ue(&r);
        cx = (cf == 1 || cf == 2) ? 2 : 1; cy = (cf == 1 ? 2 : 1) * (2 - fmo);
        if (cx * (cl + cr) >= *w || cy * (ct + cb) >= *h) return -1;
        *w -= cx * (cl + cr); *h -= cy * (ct + cb);
    }
    if (r.bad || pw > 512 || ph > 512) return -1;
    *profile = prof;
    return 0;
}
/* Find an SPS (NAL type 7) in the first `limit` bytes of an Annex-B buffer.
 * Returns 1 found+parsed, 0 no SPS, -1 SPS present but unreadable. */
static int ana_find_sps(const unsigned char *b, size_t n, size_t limit, unsigned *w, unsigned *h, unsigned *profile)
{
    size_t i, e;
    if (n > limit) n = limit;
    for (i = 0; i + 4 < n; ++i) {
        if (b[i] || b[i + 1] || b[i + 2] != 1) continue;
        if ((b[i + 3] & 0x1f) != 7) { i += 2; continue; }
        for (e = i + 4; e + 2 < n && !(b[e] == 0 && b[e + 1] == 0 && b[e + 2] <= 1); ++e) {}
        if (e + 2 >= n) e = n;
        return ana_sps_size(b + i + 4, e - (i + 4), w, h, profile) ? -1 : 1;
    }
    return 0;
}
#endif
