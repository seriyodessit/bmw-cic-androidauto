#include <stdarg.h>
/* Android Auto head-unit protocol core v13 (isolated adapter trial) - see aa_core.h. mbedTLS 3.6.7.
 *
 * Message layer as implemented by the open-source aasdk/openauto head units [I]:
 *  - Each frame payload is encrypted separately (TLS application data) once
 *    AUTH_COMPLETE is sent; multi-frame messages are FIRST (+u32 total) /
 *    MIDDLE / LAST, decrypted per frame and concatenated.
 *  - flags 0x04 (CONTROL) marks channel-control messages (channel open) on
 *    service channels; messages on channel 0 do not use it.
 * Channels declared here (openauto numbering): 1 input, 2 sensor, 3 video.
 * PCM media/speech/system channels use a bounded diagnostic sink (no speakers).
 * Video payloads are written raw to the dump file (Annex-B H.264 expected).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include "aa_core.h"
#include "aa_video.h"
#include "aap_paths.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/pk.h"
#include "mbedtls/error.h"

enum { CH_CONTROL = 0, CH_INPUT = 1, CH_SENSOR = 2, CH_VIDEO = 3 };
enum { F_FIRST = 1, F_LAST = 2, F_COMPLETE = 3, F_CONTROL = 4, F_ENC = 8 };
enum { M_VER_REQ = 1, M_VER_RESP = 2, M_SSL = 3, M_AUTH = 4, M_SD_REQ = 5, M_SD_RESP = 6,
       M_CH_OPEN_REQ = 7, M_CH_OPEN_RESP = 8, M_PING_REQ = 0x0b, M_PING_RESP = 0x0c,
       M_NAV_FOCUS_REQ = 0x0d, M_NAV_FOCUS_RESP = 0x0e, M_SHUTDOWN_REQ = 0x0f, M_SHUTDOWN_RESP = 0x10,
       M_AUDIO_FOCUS_REQ = 0x12, M_AUDIO_FOCUS_RESP = 0x13 };
/* service-channel message ids */
enum { AV_MEDIA_TS = 0x0000, AV_MEDIA = 0x0001, AV_SETUP_REQ = 0x8000, AV_START = 0x8001,
       AV_STOP = 0x8002, AV_SETUP_RESP = 0x8003, AV_ACK = 0x8004, AV_VIDEO_FOCUS_REQ = 0x8007,
       AV_VIDEO_FOCUS_IND = 0x8008,
       SENSOR_START_REQ = 0x8001, SENSOR_START_RESP = 0x8002, SENSOR_EVENT = 0x8003,
       INPUT_BINDING_REQ = 0x8002, INPUT_BINDING_RESP = 0x8003 };

#define RXCAP 262144
typedef struct {
    aa_transport_t *t;
    aa_log_fn lg;
    mbedtls_ssl_context *ssl;       /* set after TLS: frames then encrypted */
    int enc;
    unsigned char rx[RXCAP]; size_t rxn;
    unsigned char msg[RXCAP]; size_t msgn;     /* reassembled (decrypted) message */
    int msg_ch, msg_flags;
    int msg_complete;                          /* v3.1: msg holds a finished message */
    unsigned char tin[65536]; size_t tin_r, tin_w;
    unsigned char tout[65536]; size_t tout_n;
    /* video */
    int vfd; unsigned long vbytes, vframes; int vsession;
    int cfd; unsigned long cbytes;   /* v26 CAP1 framed capture */
} aa_t;

static aa_t g_aa;

static const char *ctlname(int id)
{
    switch (id) {
    case 1: return "VERSION_REQUEST"; case 2: return "VERSION_RESPONSE";
    case 3: return "SSL_HANDSHAKE"; case 4: return "AUTH_COMPLETE";
    case 5: return "SERVICE_DISCOVERY_REQUEST"; case 6: return "SERVICE_DISCOVERY_RESPONSE";
    case 7: return "CHANNEL_OPEN_REQUEST"; case 8: return "CHANNEL_OPEN_RESPONSE";
    case 0x0b: return "PING_REQUEST"; case 0x0c: return "PING_RESPONSE";
    case 0x0d: return "NAVIGATION_FOCUS_REQUEST"; case 0x0f: return "SHUTDOWN_REQUEST";
    case 0x11: return "VOICE_SESSION_REQUEST"; case 0x12: return "AUDIO_FOCUS_REQUEST";
    default: return "?";
    }
}

static void hexline(aa_t *a, const char *tag, const unsigned char *p, size_t n)
{
    char h[3 * 48 + 1];
    size_t i, m = n < 48 ? n : 48;
    for (i = 0; i < m; ++i) snprintf(h + 3 * i, 4, "%02x ", p[i]);
    h[3 * m] = 0;
    a->lg("%s len=%u: %s%s", tag, (unsigned)n, h, n > m ? "..." : "");
}

/* ---------------- protobuf writer ---------------- */
typedef struct { unsigned char b[2048]; size_t n; } pb_t;
static void pb_var(pb_t *p, unsigned long v) { do { unsigned char c = v & 0x7f; v >>= 7; p->b[p->n++] = c | (v ? 0x80 : 0); } while (v); }
static void pb_u(pb_t *p, int f, unsigned long v) { pb_var(p, (unsigned long)f << 3); pb_var(p, v); }
static void pb_bytes(pb_t *p, int f, const void *d, size_t n) { pb_var(p, ((unsigned long)f << 3) | 2); pb_var(p, n); memcpy(p->b + p->n, d, n); p->n += n; }
static void pb_str(pb_t *p, int f, const char *s) { pb_bytes(p, f, s, strlen(s)); }
static void pb_msg(pb_t *p, int f, const pb_t *m) { pb_bytes(p, f, m->b, m->n); }

/* ---------------- TLS BIO ---------------- */
static int bio_send(void *ctx, const unsigned char *b, size_t n)
{
    aa_t *a = (aa_t *)ctx;
    if (a->tout_n + n > sizeof a->tout) n = sizeof a->tout - a->tout_n;
    if (!n) return MBEDTLS_ERR_SSL_WANT_WRITE;
    memcpy(a->tout + a->tout_n, b, n);
    a->tout_n += n;
    return (int)n;
}
static int bio_recv(void *ctx, unsigned char *b, size_t n)
{
    aa_t *a = (aa_t *)ctx;
    size_t av = a->tin_w - a->tin_r;
    if (!av) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n > av) n = av;
    memcpy(b, a->tin + a->tin_r, n);
    a->tin_r += n;
    if (a->tin_r == a->tin_w) a->tin_r = a->tin_w = 0;
    return (int)n;
}
static void tin_push(aa_t *a, const unsigned char *p, size_t n)
{
    if (a->tin_r) { memmove(a->tin, a->tin + a->tin_r, a->tin_w - a->tin_r); a->tin_w -= a->tin_r; a->tin_r = 0; }
    if (a->tin_w + n > sizeof a->tin) n = sizeof a->tin - a->tin_w;
    memcpy(a->tin + a->tin_w, p, n);
    a->tin_w += n;
}

/* ---------------- frame I/O ---------------- */
static int put_frame(aa_t *a, int ch, int flags, const unsigned char *p, size_t n)
{
    unsigned char f[4 + 20000];
    if (n > 20000) return -1;
    f[0] = (unsigned char)ch; f[1] = (unsigned char)flags;
    f[2] = (unsigned char)(n >> 8); f[3] = (unsigned char)n;
    memcpy(f + 4, p, n);
    return a->t->send(a->t->ctx, f, (int)(4 + n)) == (int)(4 + n) ? 0 : -1;
}

/* send msgid+body; encrypted after AUTH (single frame, body <= 16 KB) */
static int send_msg(aa_t *a, int ch, int ctrl, int msgid, const unsigned char *body, size_t n)
{
    unsigned char m[16384 + 2];
    int flags = F_COMPLETE | (ctrl ? F_CONTROL : 0);
    if (n > 16384) return -1;
    m[0] = (unsigned char)(msgid >> 8); m[1] = (unsigned char)msgid;
    if (n) memcpy(m + 2, body, n);
    if (!a->enc) return put_frame(a, ch, flags, m, n + 2);
    {
        int w = mbedtls_ssl_write(a->ssl, m, n + 2);
        if (w != (int)(n + 2)) { a->lg("AA ssl_write %d", w); return -1; }
        w = put_frame(a, ch, flags | F_ENC, a->tout, a->tout_n);
        a->tout_n = 0;
        return w;
    }
}

#include "aa_audio.h"
#include "aa_nav.h"     /* hud-nav rc1: nav.txt opt-in, log only */
#include "aa_hud.h"     /* hud-draw rc1: hud.txt opt-in, dry run (nothing sent) */

/* v4.1: per-channel reassembly. Proven (car logs v2/v3.1/v4: 4/13/10 "AA unhandled body"
 * lines, each "ch=3 flags=0x0a" = the LAST frame of a video message arriving alone): the
 * phone interleaves frames of different channels, e.g. a complete audio frame between the
 * FIRST and LAST frame of a big video frame. Until v4 every frame was appended to ONE
 * buffer, so that audio frame closed a message made of video bytes + audio (garbage on the
 * audio channel = music cut, and the video frame lost = damaged reference until the next
 * IDR - the artefacts the periodic IDR used to hide). Now each channel has its own buffer. */
#define AA_NCH 16
static struct { unsigned char *b; size_t n, cap; } g_part[AA_NCH];
static unsigned long g_rx_orphans, g_rx_interleaved;
static int part_add(aa_t *a, int ch, int fl, const unsigned char *p, size_t n)
{
    if (ch < 0 || ch >= AA_NCH) ch = AA_NCH - 1;
    if ((fl & F_FIRST)) {
        if (g_part[ch].n) { a->lg("AA rx ch=%d: new message while %u bytes pending (dropped)", ch, (unsigned)g_part[ch].n);
            g_rx_orphans++; if (ch == CH_VIDEO) av_native_request_idr(); }
        g_part[ch].n = 0;
    } else if (!g_part[ch].n) {
        /* MIDDLE/LAST without FIRST: the start is lost, drop the rest of this message */
        if (++g_rx_orphans <= 20) a->lg("AA rx ch=%d flags=0x%02x: frame without FIRST (dropped)", ch, fl);
        if (ch == CH_VIDEO) av_native_request_idr();   /* a video frame is lost: repair with an IDR */
        return (fl & F_LAST) ? 2 : 0;
    }
    if (g_part[ch].n + n > sizeof a->msg) { a->lg("AA rx ch=%d overflow", ch); g_part[ch].n = 0; return -2; }
    if (g_part[ch].n + n > g_part[ch].cap) {
        size_t c = g_part[ch].cap ? g_part[ch].cap : 4096; unsigned char *nb;
        while (c < g_part[ch].n + n) c *= 2;
        if (c > sizeof a->msg) c = sizeof a->msg;
        nb = (unsigned char *)realloc(g_part[ch].b, c);
        if (!nb) { a->lg("AA rx ch=%d no memory", ch); g_part[ch].n = 0; return -2; }
        g_part[ch].b = nb; g_part[ch].cap = c;
    }
    memcpy(g_part[ch].b + g_part[ch].n, p, n); g_part[ch].n += n;
    { int k; for (k = 0; k < AA_NCH; k++) if (k != ch && g_part[k].n) { g_rx_interleaved++; break; } }
    if (!(fl & F_LAST)) return 0;
    memcpy(a->msg, g_part[ch].b, g_part[ch].n); a->msgn = g_part[ch].n; g_part[ch].n = 0;
    return 1;
}
static void part_reset(void) { int k; for (k = 0; k < AA_NCH; k++) g_part[k].n = 0; }

#define AA_IN_POLL_MS 10
static void input_send_queued(aa_t *a);
static int input_pending(void);
/* Read one complete message, decrypting per frame. 1 ok, 0 timeout, <0 err */
static int read_msg(aa_t *a, int timeout_ms)
{
    static unsigned char dec[65536 + 64];
    int waited = 0;
    a->msgn = 0; a->msg_complete = 0;
    for (;;) {
        while (a->rxn >= 4) {
            int ch = a->rx[0], fl = a->rx[1], pr;
            size_t sz = ((size_t)a->rx[2] << 8) | a->rx[3], dn = 0;
            size_t hdr = ((fl & F_COMPLETE) == F_FIRST) ? 8 : 4;
            if (a->rxn < hdr + sz) break;
            if (fl & F_ENC) {
                if (!a->ssl) {
                    /* Connect again after Disconnect without re-plugging: the phone may
                       still send encrypted frames of the old session. Drop them instead of
                       failing the new session. */
                    memmove(a->rx, a->rx + hdr + sz, a->rxn - hdr - sz);
                    a->rxn -= hdr + sz;
                    a->lg("V60 skipped stale encrypted frame before TLS");
                    continue;
                }
                tin_push(a, a->rx + hdr, sz);
                for (;;) {
                    int r = mbedtls_ssl_read(a->ssl, dec + dn, sizeof dec - dn);
                    if (r > 0) { dn += (size_t)r; if (dn >= sizeof dec) break; continue; }
                    if (r == MBEDTLS_ERR_SSL_WANT_READ) break;
                    { char e[96]; mbedtls_strerror(r, e, sizeof e); a->lg("AA decrypt -0x%04x %s", -r, e); }
                    return -4;
                }
            } else {
                if (sz > sizeof dec) { a->lg("AA rx overflow"); return -2; }
                memcpy(dec, a->rx + hdr, sz); dn = sz;
            }
            memmove(a->rx, a->rx + hdr + sz, a->rxn - hdr - sz);
            a->rxn -= hdr + sz;
            pr = part_add(a, ch, fl, dec, dn);
            if (pr < 0) return pr;
            if (pr == 1) { a->msg_ch = ch; a->msg_flags = fl; a->msg_complete = 1; return 1; }
        }
        if (waited >= timeout_ms) return 0;
        {
            /* v3.1: shorter polls while the microphone streams (packets every 32 ms) */
            int tmo = timeout_ms < 100 ? (timeout_ms > 0 ? timeout_ms : 1) : 100, r;
            /* v4.6.1: in the live session (encrypted), iDrive input queued by the plugin goes out
               before every USB wait, and a wait lasts at most AA_IN_POLL_MS: v4.6 sent it only
               from the main loop, i.e. after up to 100 ms with a quiet phone (static screen, no
               audio) or after a long multi-frame video message. */
            if (a->enc) { if (input_pending()) input_send_queued(a); if (tmo > AA_IN_POLL_MS) tmo = AA_IN_POLL_MS; }
            r = a->t->recv(a->t->ctx, a->rx + a->rxn, (int)(sizeof a->rx - a->rxn), tmo);
            if (r < 0) { a->lg("AA transport recv error %d", r); return -1; }
            if (r == 0) waited += tmo; else a->rxn += (size_t)r;
        }
    }
}

static int verify_any(void *p, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    aa_t *a = (aa_t *)p;
    char subj[128];
    mbedtls_x509_dn_gets(subj, sizeof subj, &crt->subject);
    a->lg("AA phone cert depth=%d flags=0x%x subject=%s", depth, (unsigned)*flags, subj);
    *flags = 0;
    return 0;
}

extern int cicaa_entropy(void *d, unsigned char *o, size_t n, size_t *olen);

/* ---------------- service discovery response ---------------- */
/* ---- v49: input + projection control from the plugin (any thread) ----
 * Only the AA session thread writes to TLS: plugin calls enqueue, the main
 * loop drains every <=100 ms. kind 1 = key (value 1 down / 0 up),
 * kind 2 = relative (rotary, value = signed steps). */
#include <pthread.h>
static pthread_mutex_t g_inmu = PTHREAD_MUTEX_INITIALIZER;
static struct { int kind, code, val; unsigned long long t; } g_inq[32];   /* v4.6.1: t = enqueue time (us) */
static volatile unsigned g_inw, g_inr;
static unsigned g_in_full;                                 /* v4.6.1: events lost on a full queue */
static unsigned long long mono_us(void);
static int input_pending(void) { return g_inw != g_inr; }   /* v4.6.1: lock-free peek (reader = session thread) */
static volatile int g_proj = 1;        /* 1 projected (AA on screen), 0 native */
static volatile int g_proj_req;        /* 1 = plugin asks projection back */
int cicaa_input(int kind, int code, int value)
{
    int ok = 0;
    pthread_mutex_lock(&g_inmu);
    if (g_inw - g_inr < 32) { unsigned i = g_inw % 32; g_inq[i].kind = kind; g_inq[i].code = code; g_inq[i].val = value; g_inq[i].t = mono_us(); g_inw++; ok = 1; }
    else g_in_full++;
    pthread_mutex_unlock(&g_inmu);
    return ok ? 0 : -1;
}
int cicaa_projection(void) { return g_proj; }
void cicaa_project(void) { g_proj_req = 1; }
/* v2: layout asked by the plugin for the NEXT session (E61 "Fullscreen": UI 720x270 so
 * the picture fills 1280x480 with square pixels), and the UI height the running/last
 * session really announced, so the plugin's geometry always matches the phone. */
static volatile int g_lay_mh, g_lay_dpi, g_lay_ui_h;
void cicaa_set_layout(int margin_h, int dpi)
{
    g_lay_mh = (margin_h > 0 && margin_h <= 320) ? margin_h : 0;
    g_lay_dpi = (dpi >= 60 && dpi <= 400) ? dpi : 0;
}
int cicaa_layout(void) { return g_lay_ui_h; }
static void pb_s32(pb_t *p, int f, int v)          /* int32 varint, negative = 10 bytes */
{
    unsigned long lo = (unsigned long)v; int i;
    pb_var(p, (unsigned long)f << 3);
    if (v >= 0) { pb_var(p, lo); return; }
    for (i = 0; i < 4; ++i) { p->b[p->n++] = (unsigned char)((lo & 0x7f) | 0x80); lo >>= 7; }
    /* bits 28..31 of v plus sign-extension ones */
    p->b[p->n++] = (unsigned char)((lo & 0x0f) | 0x70 | 0x80);
    for (i = 0; i < 4; ++i) p->b[p->n++] = 0xff;
    p->b[p->n++] = 0x01;
}
static unsigned long long mono_us(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000000ULL + (unsigned long long)t.tv_nsec / 1000ULL;
}
static void input_drain(aa_t *a);
/* Optional settings (AAP_VIDEO_TXT, AAP_DRIVER_TXT), read at every connection. */
static int read_small(const char *path, char *b, int size)
{
    int n, fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    n = read(fd, b, size - 1); close(fd);
    if (n < 0) n = 0;
    b[n] = 0; return n;
}
/* video.txt: "margin_w margin_h [dpi]". The phone draws its UI in
 * (800 - margin_w) x (480 - margin_h); a different shape needs a matching geom.txt.
 * Example for a full 1280x480 screen with the right proportions on a CIC whose video
 * scaler only takes ~600 px wide sources (E60): video.txt "200 256 96" and
 * geom.txt "100 128 600 224 0 0 1280 480".
 * Margins above 600 x 320 (UI smaller than 200 x 160) or dpi outside 60..400 are
 * ignored and the defaults kept. Returns 1 when video.txt set the margins. */
static unsigned g_vpar; static int g_vtl;   /* video.txt "par=" / "tl" (experiment) */
static int video_cfg(unsigned *mw, unsigned *mh, unsigned *dpi)
{
    char b[64]; unsigned v[3]; int k = 0; const char *p = b;
    *mw = AAP_MARGIN_W; *mh = AAP_MARGIN_H; *dpi = AAP_DPI;
    g_vpar = 0; g_vtl = 0;
    if (!read_small(AAP_VIDEO_TXT, b, sizeof b)) return 0;
    while (*p && k < 3) {
        while (*p && (*p < '0' || *p > '9')) ++p;
        if (!*p) break;
        v[k] = 0;
        while (*p >= '0' && *p <= '9') { if (v[k] < 100000) v[k] = v[k] * 10 + (unsigned)(*p - '0'); ++p; }
        ++k;
    }
    if (k >= 3 && v[2] >= 60 && v[2] <= 400) *dpi = v[2];
    if (k >= 2 && v[0] <= 600 && v[1] <= 320) {
        /* res-research (EXPERIMENT, docs/RESOLUTION-RESEARCH.md): optional words after the
         * numbers. "par=NNNNN": VideoConfiguration field 8 pixel_aspect_ratio_e4 (the phone
         * pre-squeezes its UI for a display that stretches pixels, e.g. 17778 = 720 px shown
         * 1280 px wide at 1:1 height). "tl": keep ui_config margins (UI in the top-left
         * corner instead of centred), so a 720-px-wide UI stays inside the 720 columns the
         * DM642 outputs. Without these words nothing changes. */
        const char *q = strstr(b, "par="), *t = b;
        g_vpar = 0; g_vtl = 0;
        while ((t = strstr(t, "tl")) != 0) {   /* "tl" as a word of its own */
            if ((t == b || t[-1] == ' ' || t[-1] == '\t') && (!t[2] || t[2] == ' ' || t[2] == '\t' || t[2] == '\r' || t[2] == '\n')) { g_vtl = 1; break; }
            t += 2;
        }
        if (q) {
            unsigned e = 0; q += 4;
            while (*q >= '0' && *q <= '9' && e < 1000000) e = e * 10 + (unsigned)(*q++ - '0');
            if (e >= 5000 && e <= 40000) g_vpar = e;
        }
        *mw = v[0]; *mh = v[1]; return 1;
    }
    return 0;
}
/* v4.6.2: anamorph.txt (src/libcicaa/anamorph.h). Read at every connection, after video.txt,
 * and wins over it. Returns 1 = anamorphic session: *par = pixel_aspect_ratio_e4 to announce. */
#include "anamorph.h"
static void ev_push(const char *fmt, ...);
static ana_cfg_t g_ana;
static unsigned g_ana_par;
static unsigned g_sps_w, g_sps_h, g_sps_n;   /* last logged stream size (per session) */
static int anamorph_cfg(aa_t *a, unsigned *mw, unsigned *mh, unsigned *dpi)
{
    char b[64], g[80]; const char *why = 0; unsigned par;
    int have = read_small(AAP_ANAMORPH_TXT, b, sizeof b) > 0;
    g_ana_par = 0;
    if (!ana_parse(have ? b : 0, &g_ana)) {
        if (g_ana.note) { a->lg("ANAMORPH off: %s", g_ana.note); ev_push("ANAMORPH off: %s", g_ana.note); }
        return 0;
    }
    par = ana_geom_par(read_small(AAP_GEOM_TXT, g, sizeof g) > 0 ? g : 0, g_ana.mode, &why);
    if (!par) {
        a->lg("ANAMORPH %s REFUSED: %s (need geom.txt \"0 0 720 480 %s 480\") -> normal layout",
              g_ana.mode == ANA_WIDE ? "wide" : "normal", why, g_ana.mode == ANA_WIDE ? "0 0 1280" : "160 0 960");
        ev_push("ANAMORPH REFUSED: %s", why);
        return 0;
    }
    if (why) a->lg("ANAMORPH %s", why);
    if (g_ana.note) a->lg("ANAMORPH %s", g_ana.note);
    if (g_ana.par) { a->lg("ANAMORPH par= override %u (geom.txt gives %u)", g_ana.par, par); par = g_ana.par; }
    *mw = ANA_MARGIN_W; *mh = 0; *dpi = ana_dpi(&g_ana);
    g_ana_par = par;
    return 1;
}
/* no video.txt: built-in layout, optionally the plugin's (cicaa_set_layout) */
static void video_builtin(unsigned *mh, unsigned *dpi)
{
    if (g_lay_mh) *mh = (unsigned)g_lay_mh;
    if (g_lay_dpi) *dpi = (unsigned)g_lay_dpi;
}
/* gps.txt: "off" = do not announce LOCATION and do not forward the CIC position
 * (the phone then uses its own GPS). Read at each connection. */
static int g_gps_off;
static int gps_off(void)
{
    char b[16]; const char *p = b;
    if (!read_small(AAP_GPS_TXT, b, sizeof b)) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return (p[0] == 'o' || p[0] == 'O') && (p[1] == 'f' || p[1] == 'F');
}
/* upstream-1218 (josemalm32 feature/daynight de9bc73, fixed modes only): daynight.txt "day" / "night" =
 * announce NIGHT_DATA(10) and report that state; anything else or no file = not announced, the phone
 * follows its own setting (unchanged). Read at each connection. Upstream's "car" mode (CIC light sensor)
 * needs an HmiMain address not mapped for 0947B: not ported. */
static int g_night;               /* 0 not announced, 1 day, 2 night */
static int daynight_mode(void)
{
    char b[16]; const char *p = b;
    if (!read_small(AAP_DAYNIGHT_TXT, b, sizeof b)) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (p[0] == 'd' || p[0] == 'D') return 1;
    if (p[0] == 'n' || p[0] == 'N') return 2;
    return 0;
}
/* driver.txt: "right" for right-hand drive; anything else (or no file) = left. */
static int driver_right(void)
{
    char b[16]; const char *p = b;
    if (!read_small(AAP_DRIVER_TXT, b, sizeof b)) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return *p == 'r' || *p == 'R';
}
static int send_sd_response(aa_t *a)
{
    pb_t sd, ch, sub, cfg, item;
    unsigned mw, mh, dpi; int vfile, ana, rhd = driver_right();
    g_gps_off = gps_off();
    g_night = daynight_mode();
    memset(&sd, 0, sizeof sd);
    /* channel 2: sensor DRIVING_STATUS(13). NIGHT_DATA(10) is no longer announced: 1.0
       always reported "day", which overrides the phone's automatic day/night. Without the
       sensor the phone follows its own setting (automatic = by sunset). */
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub);
    memset(&item, 0, sizeof item); pb_u(&item, 1, 13); pb_msg(&sub, 1, &item);
    /* LOCATION(1): the CIC's own position (dead reckoning with wheel/gyro sensors, so it
       stays good in tunnels, car parks and street canyons) is forwarded from the plugin,
       see input_drain(). The phone uses it for navigation instead of its own GPS. */
    if (!g_gps_off) { memset(&item, 0, sizeof item); pb_u(&item, 1, 1); pb_msg(&sub, 1, &item); }
    if (g_night) { memset(&item, 0, sizeof item); pb_u(&item, 1, 10); pb_msg(&sub, 1, &item); }
    pb_u(&ch, 1, CH_SENSOR); pb_msg(&ch, 2, &sub); pb_msg(&sd, 1, &ch);
    /* channel 3: video H.264 800x480, 30 fps (v19). Default: UI area 720x360 in the
       top-left corner (see aap_paths.h). video.txt overrides margins/dpi; then the UI is
       centred by the phone (no ui_config) and geom.txt must match. */
    vfile = video_cfg(&mw, &mh, &dpi);
    if (!vfile) video_builtin(&mh, &dpi);
    g_sps_w = g_sps_h = g_sps_n = 0;
    ana = anamorph_cfg(a, &mw, &mh, &dpi);
    if (ana) { g_vpar = 0; g_vtl = 0; }         /* anamorph.txt wins over video.txt */
    g_lay_ui_h = (vfile || ana) ? 0 : (int)(480 - mh);   /* 0 = video.txt/anamorph.txt: plugin uses geom.txt */
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub); memset(&cfg, 0, sizeof cfg);
    /* v19: field 2 frame_rate 2 = 30 fps (1 = 60 fps, what v13-v18 requested). */
    pb_u(&cfg, 1, 1); pb_u(&cfg, 2, 2); pb_u(&cfg, 3, mw); pb_u(&cfg, 4, mh); pb_u(&cfg, 5, dpi);
    if (ana) pb_u(&cfg, 8, g_ana_par);           /* v4.6.2 pixel_aspect_ratio_e4 */
    else if (vfile && g_vpar) pb_u(&cfg, 8, g_vpar);   /* pixel_aspect_ratio_e4 (experiment) */
    /* VideoConfiguration field 11 ui_config { 1 margins { 2 bottom, 4 right } }: AA puts
       its UI area in the top-left corner instead of centring it. */
    if (!vfile || g_vtl || ana) {
        pb_t ins, ui; memset(&ins, 0, sizeof ins); memset(&ui, 0, sizeof ui);
        pb_u(&ins, 2, mh); pb_u(&ins, 4, (vfile || ana) ? mw : AAP_UI_MARGIN_RIGHT);   /* bottom = margin_h (120 default) */
        pb_msg(&ui, 1, &ins); pb_msg(&cfg, 11, &ui);
    }
    pb_u(&sub, 1, 3 /* VIDEO */); pb_msg(&sub, 4, &cfg); pb_u(&sub, 5, 1);
    pb_u(&ch, 1, CH_VIDEO); pb_msg(&ch, 3, &sub); pb_msg(&sd, 1, &ch);
    /* channel 1: input - rotary/DPAD keycodes, touch 800x480 */
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub); memset(&cfg, 0, sizeof cfg);
    {   static const unsigned kc[] = {3, 4, 19, 20, 21, 22, 23, 65536, 84, 85, 87, 88, 126, 127};
        unsigned i; for (i = 0; i < sizeof kc / sizeof kc[0]; ++i) pb_u(&sub, 1, kc[i]); }
    /* v57b: no touchscreen_config -> AA uses rotary (non-touch) UI. */
    pb_u(&ch, 1, CH_INPUT); pb_msg(&ch, 4, &sub); pb_msg(&sd, 1, &ch);
    audio_discovery(&sd);
    nav_discovery(&sd);               /* hud-nav: only with nav.txt "on" */
    pb_str(&sd, 2, "CIC");            /* head_unit_name */
    pb_str(&sd, 3, "BMW CIC");        /* car_model */
    pb_str(&sd, 4, "2010");           /* car_year */
    pb_str(&sd, 5, "0000000001");     /* car_serial */
    /* driver_position (current AA protocol): 0 = left, 1 = right. Phones read the old
     * value 1 ("left_hand_drive = true") as RIGHT and put the rail on the wrong side. */
    pb_u(&sd, 6, rhd ? 1 : 0);
    pb_str(&sd, 7, "CIC lab");        /* headunit_manufacturer */
    pb_str(&sd, 8, "CIC HIGH");       /* headunit_model */
    pb_str(&sd, 9, "1");              /* sw_build */
    pb_str(&sd, 10, "1.0");           /* sw_version */
    pb_u(&sd, 11, 0);
    pb_u(&sd, 12, 0);
    if (send_msg(a, CH_CONTROL, 0, M_SD_RESP, sd.b, sd.n)) {
        a->lg("AA SERVICE_DISCOVERY_RESPONSE send failed");return -1;
    }
    a->lg("AA tx SERVICE_DISCOVERY_RESPONSE %u bytes (input/sensor/video + %s%sspeech/system + mic descriptor; capture unavailable)", (unsigned)sd.n, g_usb_media ? (g_aac ? "AAC-LC media(v56)/" : "PCM media/") : "", "PCM ");
    a->lg("AA video margins %u x %u (UI %u x %u), dpi %u, driver %s, %s", mw, mh, 800 - mw, 480 - mh, dpi, rhd ? "right" : "left", ana ? "anamorph.txt (top-left)" : vfile ? (g_vtl ? "video.txt (top-left)" : "video.txt (centred)") : "built-in (top-left)");
    if (ana) {
        a->lg("ANAMORPH %s ON: VideoConfiguration margins w %u h %u, ui_config margins bottom %u right %u, dpi %u, pixel_aspect_ratio_e4 (field 8) %u, UI 720x480 top-left -> geom.txt",
              g_ana.mode == ANA_WIDE ? "wide" : "normal", mw, mh, mh, mw, dpi, g_ana_par);
        ev_push("ANAMORPH %s ON: par %u dpi %u (round icons round = phone honoured it)", g_ana.mode == ANA_WIDE ? "wide" : "normal", g_ana_par, dpi);
    }
    else if (vfile && g_vpar) a->lg("AA video pixel_aspect_ratio_e4 %u (video.txt experiment)", g_vpar);
    if (g_nav_on) a->lg("NAV channel %d declared (NavigationStatusService, %s, min %d ms)", CH_NAV, g_nav_type >= 0 ? "raw type" : g_nav_img ? "IMAGE" : "ENUM", g_nav_ms);
    a->lg("V17 BT1 media %s", g_usb_media ? "over USB ch4 -> DSP (default v54)" : "NOT announced (BT Audio mode): phone uses Bluetooth A2DP");
    return 0;
}

static void send_sensor_events(aa_t *a)
{
    pb_t ev, s;
    memset(&ev, 0, sizeof ev); memset(&s, 0, sizeof s);
    pb_u(&s, 1, 0);                    /* driving status UNRESTRICTED (parked) */
    pb_msg(&ev, 13, &s);
    send_msg(a, CH_SENSOR, 0, SENSOR_EVENT, ev.b, ev.n);
    a->lg("AA tx sensor event (driving=parked)");
    if (g_night) {
        memset(&ev, 0, sizeof ev); memset(&s, 0, sizeof s);
        pb_u(&s, 1, g_night == 2);         /* NightModeData{1 is_night} */
        pb_msg(&ev, 10, &s);               /* SensorBatch field 10 */
        send_msg(a, CH_SENSOR, 0, SENSOR_EVENT, ev.b, ev.n);
        a->lg("AA tx sensor night=%d (daynight.txt)", g_night == 2);
    }
}

/* ---------------- v4: video flow control (ACK pacing) ----------------
 * Proven (v3.1 car log, cicaalive STAT): the phone sent 26-30 fps, ACKed at once, while the
 * DSP showed fewer frames per second; every frame is shown (skip patched out), so the delay
 * between arrival and display grew 0.1-0.26 s per second to 4-16 s = the iDrive lag.
 * AA flow control: the phone may have at most max_unacked (1, AV_SETUP_RESP) frames without
 * ACK. Now the ACK of frame s is sent only when the DSP has shown everything up to s-K
 * (cicaalive reports the shown frame seq in the ring, av_native_fc), or after hold_ms at
 * the latest. Without a v4 cicaalive attached (no picture on screen) frames are ACKed at
 * once as before. vfc.txt: "K hold_ms [guard_ms]" or "off". Guess (to be proven by the
 * "V4 FC" lines): that the phone then renders/encodes at the DSP's rate instead of queueing
 * frames on its side (phone_lag shows a phone-side queue: it would grow). */
#define FC_PEND 64
static uint32_t g_vseq;                     /* global AA video frame number (never reset) */
static struct {
    int on, k, hold_ms, bypass;             /* bypass (v4.5): DSP queue > 48 logged (until < 16); pacing stays on */
    uint32_t recv, acked;                   /* seq of the last frame received / ACKed */
    unsigned long long t_recv[FC_PEND];     /* arrival time of pending frames */
    int sess;                               /* video session of the pending frames */
    /* stats (reset every report) */
    unsigned long n_rx, n_ack, n_imm, n_timeout, n_over, hold_sum_us, hold_max_us, lag_max_us, lag_sum_us, n_lag;
    unsigned long long last_rep, last_rx; unsigned long gap_max_us;
    long long lag_min; int lag_init;
} g_fc;
static void fc_cfg(aa_t *a)
{
    char b[48]; unsigned v[3]; int k = 0; const char *p = b;
    /* v4.1 defaults. v4 car log (K=2, 250 ms): the DSP shows a frame only when ~5 newer
       ones were sent (queue 4-7 at 3.5 and at 8 fps, delay = 5 frames / fps), so K=2 was
       never reached: every ACK waited the full 250 ms -> the phone sent 4-8 fps and queued
       ~3 frames on its side (phone_lag 340-850 ms). Now K above that depth: ACKs go out at
       once while the DSP keeps up, and are paced by its shown frames only when it falls
       more than K behind; 150 ms at most. */
    g_fc.on = 1; g_fc.k = 7; g_fc.hold_ms = 150;
    if (read_small(AAP_VFC_TXT, b, sizeof b)) {
        while (*p == ' ' || *p == '	') ++p;
        if ((p[0] == 'o' || p[0] == 'O') && (p[1] == 'f' || p[1] == 'F')) g_fc.on = 0;
        else {
            while (*p && k < 3) {
                while (*p && (*p < '0' || *p > '9')) ++p;
                if (!*p) break;
                v[k] = 0; while (*p >= '0' && *p <= '9') { if (v[k] < 100000) v[k] = v[k] * 10 + (unsigned)(*p - '0'); ++p; }
                ++k;
            }
            if (k >= 1 && v[0] >= 1 && v[0] <= 40) g_fc.k = (int)v[0];
            if (k >= 2 && v[1] >= 40 && v[1] <= 2000) g_fc.hold_ms = (int)v[1];
        }
    }
    g_fc.recv = g_fc.acked = g_vseq; g_fc.lag_init = 0; g_fc.last_rep = 0; g_fc.bypass = 0;
    a->lg("V4 FC video flow control %s: K=%d frames, hold max %d ms, max_unacked 1", g_fc.on ? "ON" : "OFF (ACK at once, v3.1)", g_fc.k, g_fc.hold_ms);
}
static int fc_send_ack(aa_t *a, int sess)
{
    pb_t ack; memset(&ack, 0, sizeof ack);
    pb_u(&ack, 1, (unsigned long)sess); pb_u(&ack, 2, 1);
    return send_msg(a, CH_VIDEO, 0, AV_ACK, ack.b, ack.n);
}
/* ACK every pending frame that may be ACKed now. Returns <0 on send error. */
static int fc_pump(aa_t *a)
{
    uint32_t done, dspq, fps10; int active;
    unsigned long long now;
    if (g_fc.acked == g_fc.recv) return 0;
    av_native_fc(&done, &dspq, &fps10, &active);
    if (g_fc.on && active && dspq > 48 && !g_fc.bypass) {
        /* v4.1-v4.3 switched flow control off for the whole AA connection here (v4.3 car log
           cicaa.log "V4 FC off ... dsp q=71" at 151.74: phone at 30 fps for the rest of the
           drive, DSP <= 25 -> queue +5/s -> restart loop). v4.4A ACKed at once while it lasted;
           v4.5: log only - a DSP that does not retire frames gets one frame per hold_ms
           (the timeout path below), cicaalive recovers it (DSP reboot). */
        g_fc.bypass = 1;
        a->lg("V4.5 FC DSP queue %u frames (DSP not showing): ACKs paced by the %d ms timeout", (unsigned)dspq, g_fc.hold_ms);
    } else if (g_fc.bypass && dspq < 16) {
        g_fc.bypass = 0; a->lg("V4.5 FC DSP queue back to %u frames", (unsigned)dspq);
    }
    now = mono_us();
    while (g_fc.acked != g_fc.recv) {
        uint32_t s = g_fc.acked + 1;
        unsigned long long t = g_fc.t_recv[s % FC_PEND];
        int ok = !g_fc.on || !active || (int32_t)(s - done) <= g_fc.k, to = 0;
        if (!ok && now - t >= (unsigned long long)g_fc.hold_ms * 1000ULL) ok = to = 1;
        if (!ok) break;
        if (fc_send_ack(a, g_fc.sess)) return -1;
        g_fc.acked = s; g_fc.n_ack++;
        if (to) g_fc.n_timeout++;
        if (!g_fc.on || !active) g_fc.n_imm++;
        else { unsigned long h = (unsigned long)(now - t); g_fc.hold_sum_us += h; if (h > g_fc.hold_max_us) g_fc.hold_max_us = h; }
    }
    return 0;
}
static int fc_pending(void) { return g_fc.acked != g_fc.recv; }
/* AV_STOP / new session: whatever is pending is ACKed now (the phone restarts its stream) */
static void fc_flush(aa_t *a) { while (g_fc.acked != g_fc.recv) { fc_send_ack(a, g_fc.sess); g_fc.acked++; } }
static void fc_report(aa_t *a)
{
    uint32_t done, dspq, fps10; int active; unsigned long long now = mono_us();
    if (!g_fc.last_rep) { g_fc.last_rep = now; return; }
    if (now - g_fc.last_rep < 2000000ULL) return;
    av_native_fc(&done, &dspq, &fps10, &active);
    a->lg("V4 FC %s rx=%lu/2s interleaved=%lu lost_msgs=%lu | acks=%lu imm=%lu timeout=%lu over_window=%lu hold avg=%lu max=%lu ms | dsp q=%u shown=%u.%u fps | rx gap max=%lu ms | phone_lag avg=%lu max=%lu ms",
          active ? (g_fc.on ? (g_fc.bypass ? "dsp-bigq" : "dsp") : "off") : "no-reader", g_fc.n_rx, g_rx_interleaved, g_rx_orphans, g_fc.n_ack, g_fc.n_imm, g_fc.n_timeout, g_fc.n_over,
          (g_fc.n_ack - g_fc.n_imm) ? g_fc.hold_sum_us / (g_fc.n_ack - g_fc.n_imm) / 1000 : 0, g_fc.hold_max_us / 1000,
          (unsigned)dspq, (unsigned)(fps10 / 10), (unsigned)(fps10 % 10), g_fc.gap_max_us / 1000,
          g_fc.n_lag ? g_fc.lag_sum_us / g_fc.n_lag / 1000 : 0, g_fc.lag_max_us / 1000);
    g_fc.n_rx = g_fc.n_ack = g_fc.n_imm = g_fc.n_timeout = g_fc.n_over = g_fc.hold_sum_us = g_fc.hold_max_us = 0;
    g_fc.lag_max_us = g_fc.lag_sum_us = g_fc.n_lag = 0; g_fc.gap_max_us = 0;
    g_fc.last_rep = now;
}
static void fc_frame_in(aa_t *a, int id, const unsigned char *p, size_t n, uint32_t seq)
{
    unsigned long long now = mono_us();
    (void)a;
    if (g_fc.acked != g_fc.recv) g_fc.n_over++;          /* phone sent although an ACK was held */
    if (g_fc.recv - g_fc.acked >= FC_PEND - 1) fc_flush(a);   /* never let the table overflow */
    g_fc.recv = seq; g_fc.t_recv[seq % FC_PEND] = now; g_fc.n_rx++; g_fc.sess = a->vsession;
    if (g_fc.last_rx && now - g_fc.last_rx > g_fc.gap_max_us) g_fc.gap_max_us = (unsigned long)(now - g_fc.last_rx);
    g_fc.last_rx = now;
    if (id == AV_MEDIA_TS && n >= 8) {   /* phone timestamp (us): arrival - stamp - min = phone/USB queue */
        unsigned long long ts = 0; int j; long long d, lag;
        for (j = 0; j < 8; j++) ts = (ts << 8) | p[j];
        d = (long long)(now - ts);
        if (!g_fc.lag_init || d < g_fc.lag_min) { g_fc.lag_min = d; g_fc.lag_init = 1; }
        lag = d - g_fc.lag_min;
        if (lag >= 0 && lag < 60000000LL) { g_fc.lag_sum_us += (unsigned long)lag; g_fc.n_lag++; if ((unsigned long)lag > g_fc.lag_max_us) g_fc.lag_max_us = (unsigned long)lag; }
    }
}

/* ---------------- v4.5.2: IDR / phone stream restart markers for plugin.log ----------------
 * Every IDR request (= video focus toggle, the phone stops and restarts its stream ~0.5 s later)
 * and every phone video stop/start is queued here; the plugin (HMI thread, auto_tick) takes them
 * with cicaa_event() and writes "AAEV ..." lines into plugin.log, so a DSP stop can be matched
 * to its trigger at a glance. Never blocks: a full queue drops the oldest (counted). */
static const char *idr_reason(int r)
{
    switch (r) {
    case 2: return "cicaalive DSP session start/recovery";
    case 3: return "still waiting for IDR (3 s re-request)";
    case 4: return "periodic IDR refresh";
    case 5: return "backlog drained after resync/guard";
    case 6: return "lost video message (reassembly)";
    default: return "reader request (unknown reason)";
    }
}
#define EVQ_N 16
static char g_evq[EVQ_N][96]; static unsigned g_evw, g_evr, g_evdrop;
static pthread_mutex_t g_evmu = PTHREAD_MUTEX_INITIALIZER;
static void ev_push(const char *fmt, ...)
{
    va_list ap; char b[96];
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    pthread_mutex_lock(&g_evmu);
    if (g_evw - g_evr >= EVQ_N) { g_evr++; g_evdrop++; }
    memcpy(g_evq[g_evw % EVQ_N], b, sizeof b); g_evw++;
    pthread_mutex_unlock(&g_evmu);
}
/* exported: next pending event text (copied into a static buffer), 0 = none. One consumer (plugin). */
const char *cicaa_event(void)
{
    static char out[120]; const char *r = 0;
    pthread_mutex_lock(&g_evmu);
    if (g_evr != g_evw) {
        if (g_evdrop) { snprintf(out, sizeof out, "AAEV (%u events dropped) %s", g_evdrop, g_evq[g_evr % EVQ_N]); g_evdrop = 0; }
        else snprintf(out, sizeof out, "AAEV %s", g_evq[g_evr % EVQ_N]);
        g_evr++; r = out;
    }
    pthread_mutex_unlock(&g_evmu);
    return r;
}

static int on_video(aa_t *a, int id, const unsigned char *p, size_t n)
{
    size_t off = (id == AV_MEDIA_TS) ? 8 : 0;   /* u64 timestamp first */
    uint32_t seq = g_vseq + 1;
    if (n < off || av_push(id, p, n, seq)) {
        a->lg("V13 VIDEO_REJECTED id=%d bytes=%u; no ACK",id,(unsigned)n);
        return -1;
    }
    {   /* v4.6.2: log the coded stream size from the SPS (first 256 bytes of a frame; only changes) */
        unsigned w, h, prof; int r = ana_find_sps(p + off, n - off, 256, &w, &h, &prof);
        if (r && g_sps_n < 8 && (r < 0 ? g_sps_w != 1 : (w != g_sps_w || h != g_sps_h))) {
            g_sps_n++;
            if (r < 0) { g_sps_w = 1; g_sps_h = 0; a->lg("AA video SPS: size not readable"); }
            else {
                g_sps_w = w; g_sps_h = h;
                a->lg("AA video stream %ux%u (H.264 SPS, profile %u)%s", w, h, prof, g_ana_par ? " - anamorph: UI expected in x 0..719" : "");
                ev_push("phone stream %ux%u profile %u%s", w, h, prof, g_ana_par ? " (anamorph)" : "");
            }
        }
    }
    if (a->vfd >= 0 && a->vbytes < 16UL * 1024 * 1024) {
        write(a->vfd, p + off, n - off);
        a->vbytes += n - off;
    }
    /* v26 CAP1: one record per AA message, keeps boundaries + timestamp.
       record = 'V' id(1) ts(8, raw BE, 0 if none) len(4 BE) payload */
    if (a->cfd >= 0 && a->cbytes < 32UL * 1024 * 1024) {
        unsigned char h[14]; size_t len = n - off;
        memset(h, 0, sizeof h);
        h[0] = 'V'; h[1] = (unsigned char)id;
        if (off) memcpy(h + 2, p, 8);
        h[10] = (unsigned char)(len >> 24); h[11] = (unsigned char)(len >> 16);
        h[12] = (unsigned char)(len >> 8);  h[13] = (unsigned char)len;
        if (write(a->cfd, h, sizeof h) == (int)sizeof h && write(a->cfd, p + off, len) == (int)len)
            a->cbytes += sizeof h + len;
        else { close(a->cfd); a->cfd = -1; }
    }
    if (a->vframes < 3) hexline(a, "AA video", p + off, n - off);
    ++a->vframes;
    if (a->vframes % 30 == 1)
        a->lg("AA video frames=%lu bytes=%lu", a->vframes, a->vbytes);
    g_vseq = seq;
    fc_frame_in(a, id, p, n, seq);              /* v4: ACK paced by the DSP (fc_pump) */
    if (fc_pump(a)) return -1;
    /* v47 LIVE1: reader (cicaalive) attached late -> force a fresh IDR by
       toggling video focus native(2) -> projected(1). */
    { int why = av_native_want_idr(); if (why) {
        pb_t f; memset(&f, 0, sizeof f); pb_u(&f, 1, 2); pb_u(&f, 2, 0);
        send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
        memset(&f, 0, sizeof f); pb_u(&f, 1, 1); pb_u(&f, 2, 0);
        send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
        a->lg("V47 IDR request: video focus toggled (reason %d: %s)", why, idr_reason(why));
        ev_push("IDR request -> phone stream restart, reason %d: %s", why, idr_reason(why));
    } }
    return 0;
}

/* dispatch one decrypted message; returns 1 to stop */
/* v49: send queued iDrive input as InputEventIndication (msg 0x8001, ch 1):
 * {1 timestamp_us, 4 KeyEvent{1 Key{1 keycode, 2 down, 3 meta, 4 longpress}},
 *  6 RelativeEvent{1 Rel{1 keycode, 2 delta}}}. Also projection re-request. */
/* v4.6.1: iDrive input latency (plugin hook -> cicaa_input -> sent to the phone), per type:
 * rot = rotary (RelativeEvent), ok = DPAD_CENTER 23, dir = DPAD 19..22, back = BACK 4,
 * key = any other key. One "V4.6.1 INPUT" line per 10 s with events. The plugin calls
 * cicaa_input() synchronously from its CIC controller hooks, so enqueue time = hook time. */
static struct { unsigned long n, sum_us, max_us; } g_inlat[5];
static unsigned long long g_inlat_t0; static unsigned g_inlat_qmax, g_inlat_full0;
static const char *const g_inlat_name[5] = {"rot", "ok", "dir", "back", "key"};
static void input_lat(aa_t *a, int kind, int code, unsigned long long t_in, unsigned depth)
{
    unsigned long long now = mono_us(); unsigned long us = (unsigned long)(now - t_in);
    int c = kind == CICAA_IN_REL ? 0 : code == 23 ? 1 : (code >= 19 && code <= 22) ? 2 : code == 4 ? 3 : 4;
    if (now < t_in) us = 0;
    g_inlat[c].n++; g_inlat[c].sum_us += us; if (us > g_inlat[c].max_us) g_inlat[c].max_us = us;
    if (depth > g_inlat_qmax) g_inlat_qmax = depth;
    if (!g_inlat_t0) g_inlat_t0 = now;
    if (now - g_inlat_t0 >= 10000000ULL) {
        char b[256]; int o = 0, k;
        for (k = 0; k < 5; k++) if (g_inlat[k].n)
            o += snprintf(b + o, sizeof b - (size_t)o, " %s n=%lu avg=%lu max=%lu", g_inlat_name[k], g_inlat[k].n,
                          g_inlat[k].sum_us / g_inlat[k].n / 1000, g_inlat[k].max_us / 1000);
        a->lg("V4.6.1 INPUT latency ms (hook -> sent):%s | queue max %u, lost %u", o ? b : " none", g_inlat_qmax, g_in_full - g_inlat_full0);
        memset(g_inlat, 0, sizeof g_inlat); g_inlat_qmax = 0; g_inlat_full0 = g_in_full; g_inlat_t0 = now;
    }
}
static void input_send_queued(aa_t *a)
{
    for (;;) {
        int kind, code, val; pb_t ev, outer, item; unsigned long long ts, t_in; unsigned depth;
        pthread_mutex_lock(&g_inmu);
        if (g_inr == g_inw) { pthread_mutex_unlock(&g_inmu); break; }
        depth = g_inw - g_inr;
        { unsigned i = g_inr++ % 32; kind = g_inq[i].kind; code = g_inq[i].code; val = g_inq[i].val; t_in = g_inq[i].t; }
        pthread_mutex_unlock(&g_inmu);
        if (kind == CICAA_IN_BYEBYE) {
            /* Disconnect button: ByeByeRequest{1 reason = 1 USER_SELECTION} on the control
               channel. The phone closes AA cleanly and answers SHUTDOWN_RESPONSE (0x10),
               which ends the session (dispatch). Before, AA kept running on the phone
               after the CIC side stopped. */
            memset(&ev, 0, sizeof ev); pb_u(&ev, 1, 1);
            send_msg(a, CH_CONTROL, 0, M_SHUTDOWN_REQ, ev.b, ev.n);
            a->lg("V58 disconnect: SHUTDOWN_REQUEST sent");
            continue;
        }
        if (kind == CICAA_IN_LOCATION) {
            /* V61: CIC position from the plugin (RHMI data model vehicle.location, text
               "lat,lon" in CIC units: 2^32 = 360 degrees) -> SensorEvent{1 LocationData{
               1 timestamp, 2 latitude_e7, 3 longitude_e7, 4 accuracy_e3}} on the sensor
               channel. e7 = raw * 360e7 / 2^32 = (raw * 1.8e9) >> 31. Accuracy is reported
               as 10 m. Only sent once video runs (the session is fully up). The plugin
               delivers about one position per second. Car test: AA navigation followed the
               car smoothly, also in tunnels and an underground car park. */
            static unsigned gps_sent;
            int lat_e7 = (int)(((long long)code * 1800000000LL) >> 31);
            int lon_e7 = (int)(((long long)val * 1800000000LL) >> 31);
            if (!a->vframes || g_gps_off) continue;
            memset(&ev, 0, sizeof ev); memset(&item, 0, sizeof item);
            ts = mono_us();
            pb_u(&item, 1, (unsigned long)(ts & 0xffffffffUL));
            pb_s32(&item, 2, lat_e7); pb_s32(&item, 3, lon_e7); pb_u(&item, 4, 10000);
            pb_msg(&ev, 1, &item);
            send_msg(a, CH_SENSOR, 0, SENSOR_EVENT, ev.b, ev.n);
            if (++gps_sent == 1 || !(gps_sent & 63))
                a->lg("V61 GPS -> phone #%u lat_e7=%d lon_e7=%d", gps_sent, lat_e7, lon_e7);
            continue;
        }
        memset(&ev, 0, sizeof ev); memset(&outer, 0, sizeof outer); memset(&item, 0, sizeof item);
        ts = mono_us();
        pb_var(&ev, (1UL << 3)); pb_var(&ev, (unsigned long)(ts & 0xffffffffUL));   /* 32-bit us, wraps after 71 min */
        pb_u(&item, 1, (unsigned long)code);
        if (kind == CICAA_IN_KEY) { pb_u(&item, 2, val ? 1 : 0); pb_u(&item, 3, 0); pb_u(&item, 4, 0); pb_msg(&outer, 1, &item); pb_msg(&ev, 4, &outer); }
        else { pb_s32(&item, 2, val); pb_msg(&outer, 1, &item); pb_msg(&ev, 6, &outer); }
        send_msg(a, CH_INPUT, 0, 0x8001, ev.b, ev.n);
        a->lg("V49 input kind=%d code=%d val=%d lat=%lu ms q=%u", kind, code, val, (unsigned long)((mono_us() - t_in) / 1000), depth);
        input_lat(a, kind, code, t_in, depth);
    }
}
static void input_drain(aa_t *a)
{
    input_send_queued(a);
    {   /* IDR request of a (re)attached cicaalive: answered here, every <= 100 ms. 1.0 only
           checked it in on_video(), i.e. when the phone sent a frame - which it does not do
           while the screen is static, so the picture stayed black after a display restart. */
        int idr = av_native_want_idr();
        if (idr || g_proj_req) {
            pb_t f; g_proj_req = 0; g_proj = 1;
            if (idr) {                     /* NATIVE -> PROJECTED forces a fresh IDR */
                memset(&f, 0, sizeof f); pb_u(&f, 1, 2); pb_u(&f, 2, 0);
                send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
            }
            memset(&f, 0, sizeof f); pb_u(&f, 1, 1); pb_u(&f, 2, 0);
            send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
            a->lg("V49 focus PROJECTED (plugin / IDR request%s%s)", idr ? ": " : "", idr ? idr_reason(idr) : "");
            if (idr) ev_push("IDR request -> phone stream restart, reason %d: %s", idr, idr_reason(idr));
        }
    }
}
#include "aa_micpump.h"
static int dispatch(aa_t *a, int *stage, char *summary, size_t sn)
{
    int ch = a->msg_ch, id;
    const unsigned char *b;
    size_t n;
    pb_t r;
    if (a->msgn < 2) return 0;
    id = (a->msg[0] << 8) | a->msg[1];
    b = a->msg + 2; n = a->msgn - 2;
    memset(&r, 0, sizeof r);
    if (!((ch == CH_VIDEO || (ch >= 4 && ch <= 6)) &&
          (id == AV_MEDIA || id == AV_MEDIA_TS)))
        a->lg("AA rx ch=%d flags=0x%02x msg=0x%04x %s len=%u", ch, a->msg_flags, id,
              ch == CH_CONTROL || (a->msg_flags & F_CONTROL) ? ctlname(id) : "service", (unsigned)n);
    if ((a->msg_flags & F_CONTROL) && id == M_CH_OPEN_REQ) {     /* channel open on service channel */
        if (ch >= 4 && ch <= 6 && audio_open(a,ch)) {
            pb_u(&r,1,1);send_msg(a,ch,1,M_CH_OPEN_RESP,r.b,r.n);return 1;
        }
        pb_u(&r, 1, 0);                                         /* STATUS OK */
        send_msg(a, ch, 1, M_CH_OPEN_RESP, r.b, r.n);
        a->lg("AA channel %d opened", ch);
        if (ch == CH_SENSOR) send_sensor_events(a);
        return 0;
    }
    if (ch == CH_CONTROL) {
        switch (id) {
        case M_SD_REQ:
            hexline(a, "AA SD request", b, n);
            mic_cfg(a);                       /* v3.1: mic.txt, read at every connection */
            fc_cfg(a);                        /* v4: vfc.txt */
            nav_cfg(a);                       /* hud-nav: nav.txt */
            hud_cfg(a);                       /* hud-draw: hud.txt (after nav_cfg) */
            if (send_sd_response(a)) return 1;
            if (*stage < 4) *stage = 4;
            snprintf(summary, sn, "SD answered; waiting for channels");
            return 0;
        case M_PING_REQ:
            pb_u(&r, 1, 0);   /* timestamp */
            send_msg(a, CH_CONTROL, 0, M_PING_RESP, r.b, r.n);
            return 0;
        case M_AUDIO_FOCUS_REQ: {
            unsigned long focus;int present;unsigned state;
            if(audio_uint(b,n,1,&focus,&present) || !present || focus<1 || focus>4) return 1;
            /* RELEASE=4 -> LOSS=3, GAIN_TRANSIENT=2, GAIN_NAVI=3 -> guidance=7. */
            state=focus==4?3:focus==3?7:(unsigned)focus;
            pb_u(&r,1,state);
            a->lg("AA audio focus request=%lu state=%u",focus,state);
            return send_msg(a,CH_CONTROL,0,M_AUDIO_FOCUS_RESP,r.b,r.n)!=0;
        }
        case M_NAV_FOCUS_REQ:
            pb_u(&r, 1, 2);   /* PROJECTED */
            send_msg(a, CH_CONTROL, 0, M_NAV_FOCUS_RESP, r.b, r.n);
            return 0;
        case M_SHUTDOWN_REQ:
            send_msg(a, CH_CONTROL, 0, M_SHUTDOWN_RESP, 0, 0);
            a->lg("AA phone requested shutdown");
            return 1;
        case 0x11:                            /* v4.6.2: VOICE_SESSION_REQUEST (phone assistant on/off) */
            hexline(a, "AA ctrl body", b, n);
            mic_voice_session(a, b, n);
            return 0;
        case M_SHUTDOWN_RESP:                 /* answer to our Disconnect (V58) */
            a->lg("V58 phone confirmed shutdown");
            return 1;
        default:
            hexline(a, "AA ctrl body", b, n);
            return 0;
        }
    }
    if (ch >= 4 && ch <= 6) return audio_dispatch(a,ch,id,b,n);
    if (ch == 7) return microphone_dispatch(a,id,b,n);
    if (ch == CH_NAV && g_nav_on) { int nr = nav_dispatch(a,id,b,n); hud_nav(a,id,b,n); return nr; }
    if (ch == CH_SENSOR && id == SENSOR_START_REQ) {
        pb_u(&r, 1, 0);
        send_msg(a, CH_SENSOR, 0, SENSOR_START_RESP, r.b, r.n);
        send_sensor_events(a);
        return 0;
    }
    if (ch == CH_INPUT && id == INPUT_BINDING_REQ) {
        pb_u(&r, 1, 0);
        send_msg(a, CH_INPUT, 0, INPUT_BINDING_RESP, r.b, r.n);
        if (*stage < 5) *stage = 5;
        return 0;
    }
    if (ch == CH_VIDEO) {
        if (id == AV_SETUP_REQ) {
            hexline(a, "AA video setup", b, n);
            pb_u(&r, 1, 2);   /* MEDIA_STATUS READY [I] */
            pb_u(&r, 2, 1);   /* max_unacked */
            pb_u(&r, 3, 0);   /* configs: index 0 */
            send_msg(a, CH_VIDEO, 0, AV_SETUP_RESP, r.b, r.n);
            memset(&r, 0, sizeof r);
            pb_u(&r, 1, 1);   /* VIDEO_FOCUS_MODE FOCUSED */
            pb_u(&r, 2, 0);   /* unrequested=false */
            send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, r.b, r.n);
            a->lg("AA video setup answered + focus given");
            return 0;
        }
        if (id == AV_START) {
            hexline(a, "AA video start", b, n);
            /* field 1 = session id */
            if (n >= 2 && b[0] == 0x08) a->vsession = b[1] & 0x7f;
            if (av_open(a->lg, 800, 480)) { snprintf(summary,sn,"V13 adapter not available"); return 1; }
            if (*stage < 6) *stage = 6;
            snprintf(summary, sn, "VIDEO START session %d", a->vsession);
            ev_push("phone video START session %d", a->vsession);
            return 0;
        }
        if (id == AV_STOP) { fc_flush(a); av_close(); a->lg("AA video stop + V13 adapter closed"); ev_push("phone video STOP (frames so far %lu)", a->vframes); return 0; }
        if (id == AV_VIDEO_FOCUS_REQ) {
            /* v49: VideoFocusRequest {1 disp, 2 mode, 3 reason}; mode 2 = NATIVE =
             * user pressed the AA "exit to car" button. */
            unsigned long mode = 0; int has = 0;
            hexline(a, "AA video focus request", b, n);
            if (audio_uint(b, n, 2, &mode, &has) || !has) mode = 1;
            g_proj = (mode == 2) ? 0 : 1;
            pb_u(&r, 1, g_proj ? 1 : 2); pb_u(&r, 2, 0);
            send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, r.b, r.n);
            a->lg("V49 video focus -> %s", g_proj ? "PROJECTED" : "NATIVE (exit to car)");
            ev_push("phone focus request -> %s", g_proj ? "PROJECTED" : "NATIVE (exit to car)");
            return 0;
        }
        if (id == AV_MEDIA || id == AV_MEDIA_TS) {
            if (on_video(a, id, b, n)) { snprintf(summary,sn,"V13 video adapter error (see log)"); return 1; }
            if (*stage < 7) *stage = 7;
            snprintf(summary, sn, "VIDEO H.264 received: %lu frames, %lu bytes", a->vframes, a->vbytes);
            return 0;
        }
    }
    hexline(a, "AA unhandled body", b, n);
    return 0;
}

int aa_session(aa_transport_t *t, const aa_pki_t *pki, aa_log_fn lg, aa_status_fn st,
               char *summary, size_t sn)
{
    aa_t *a = &g_aa;
    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context rng;
    mbedtls_x509_crt crt;
    mbedtls_pk_context key;
    mbedtls_ssl_config cfg;
    mbedtls_ssl_context ssl;
    unsigned char body[8];
    int stage = 0, rc, i, idle_ms = 0;
    char e[100];

    memset(a, 0, sizeof *a);
    part_reset();
    audio_reset();
    g_mic.on = 0; g_mic.st = MS_OFF; g_mic.tail_us = 0; g_mic_route_want = 0; g_mic_routed = 0;
    g_mic.holding = 0; g_mic.vs_us = 0; g_mic.routed_log = 0;   /* v4.6.2 */
    a->t = t; a->lg = lg; a->vfd = -1; a->cfd = -1;
    mbedtls_entropy_init(&ent); mbedtls_ctr_drbg_init(&rng);
    mbedtls_x509_crt_init(&crt); mbedtls_pk_init(&key);
    mbedtls_ssl_config_init(&cfg); mbedtls_ssl_init(&ssl);
    snprintf(summary, sn, "no response from phone");

    /* 1. version */
    st("AA: VERSION_REQUEST");
    body[0] = 0; body[1] = 1; body[2] = 0; body[3] = 1;
    if (send_msg(a, CH_CONTROL, 0, M_VER_REQ, body, 4)) { lg("AA send version failed"); goto out; }
    rc = read_msg(a, 5000);
    if (rc != 1) { lg("AA no VERSION_RESPONSE rc=%d", rc); goto out; }
    hexline(a, "AA rx", a->msg, a->msgn);
    if (a->msgn >= 8 && ((a->msg[0] << 8) | a->msg[1]) == M_VER_RESP) {
        int maj = (a->msg[2] << 8) | a->msg[3], min = (a->msg[4] << 8) | a->msg[5];
        int stt = (a->msg[6] << 8) | a->msg[7];
        lg("AA VERSION_RESPONSE %d.%d status=%d (%s)", maj, min, stt, stt == 0 ? "MATCH" : "MISMATCH");
        snprintf(summary, sn, "version %d.%d %s", maj, min, stt == 0 ? "OK" : "MISMATCH");
        if (stt != 0) goto out;
        stage = 1;
    } else { lg("AA unexpected message instead of version"); goto out; }

    /* 2. TLS (head unit = client) */
    st("AA: TLS handshake");
    mbedtls_entropy_add_source(&ent, cicaa_entropy, 0, 32, MBEDTLS_ENTROPY_SOURCE_STRONG);
    if ((rc = mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &ent, (const unsigned char *)"cicaa", 5))) { lg("AA drbg -0x%04x", -rc); goto out; }
    if ((rc = mbedtls_x509_crt_parse(&crt, pki->crt, pki->crt_len))) { mbedtls_strerror(rc, e, sizeof e); lg("AA HU cert parse -0x%04x %s", -rc, e); goto out; }
    if ((rc = mbedtls_pk_parse_key(&key, pki->key, pki->key_len, 0, 0, mbedtls_ctr_drbg_random, &rng))) { mbedtls_strerror(rc, e, sizeof e); lg("AA HU key parse -0x%04x %s", -rc, e); goto out; }
    {   char subj[160]; mbedtls_x509_dn_gets(subj, sizeof subj, &crt.subject);
        lg("AA HU cert (%s): %s", pki->origin, subj); }
    mbedtls_ssl_config_defaults(&cfg, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    mbedtls_ssl_conf_min_tls_version(&cfg, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&cfg, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_authmode(&cfg, MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_verify(&cfg, verify_any, a);
    mbedtls_ssl_conf_rng(&cfg, mbedtls_ctr_drbg_random, &rng);
    {   static const int suites[] = {MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                                     MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
                                     MBEDTLS_TLS_RSA_WITH_AES_128_GCM_SHA256,
                                     MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA, 0};
        mbedtls_ssl_conf_ciphersuites(&cfg, suites); }
    if ((rc = mbedtls_ssl_conf_own_cert(&cfg, &crt, &key))) { lg("AA own cert -0x%04x", -rc); goto out; }
    if ((rc = mbedtls_ssl_setup(&ssl, &cfg))) { lg("AA ssl setup -0x%04x", -rc); goto out; }
    mbedtls_ssl_set_bio(&ssl, a, bio_send, bio_recv, 0);
    for (i = 0; i < 60; ++i) {
        rc = mbedtls_ssl_handshake(&ssl);
        if (a->tout_n) {
            lg("AA tx SSL_HANDSHAKE %u bytes", (unsigned)a->tout_n);
            if (send_msg(a, CH_CONTROL, 0, M_SSL, a->tout, a->tout_n)) { lg("AA send ssl failed"); goto out; }
            a->tout_n = 0;
        }
        if (rc == 0) break;
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            mbedtls_strerror(rc, e, sizeof e);
            lg("AA TLS FAIL -0x%04x %s (phone alert = HU certificate rejected?)", -rc, e);
            snprintf(summary, sn, "version OK, TLS failed -0x%04x", -rc);
            goto out;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ) {
            int r = read_msg(a, 8000);
            if (r != 1) { lg("AA TLS waiting phone rc=%d", r); snprintf(summary, sn, "version OK, TLS no response"); goto out; }
            if (a->msgn >= 2 && ((a->msg[0] << 8) | a->msg[1]) == M_SSL) {
                lg("AA rx SSL_HANDSHAKE %u bytes", (unsigned)(a->msgn - 2));
                tin_push(a, a->msg + 2, a->msgn - 2);
            } else hexline(a, "AA rx (no SSL) ", a->msg, a->msgn);
        }
    }
    if (rc != 0) { lg("AA TLS did not finish"); goto out; }
    lg("AA TLS_OK %s %s verify=0x%x", mbedtls_ssl_get_version(&ssl), mbedtls_ssl_get_ciphersuite(&ssl),
       (unsigned)mbedtls_ssl_get_verify_result(&ssl));
    stage = 2;
    snprintf(summary, sn, "TLS OK %s", mbedtls_ssl_get_ciphersuite(&ssl));

    /* 3. AUTH_COMPLETE in clear; afterwards everything is encrypted */
    body[0] = 0x08; body[1] = 0x00;
    if (send_msg(a, CH_CONTROL, 0, M_AUTH, body, 2)) goto out;
    lg("AA tx AUTH_COMPLETE");
    stage = 3;
    a->ssl = &ssl;
    a->enc = 1;
#ifdef CICAA_HOST_TEST
    a->vfd = open("aa_video.h264", O_WRONLY | O_CREAT | O_TRUNC | 0x8000, 0644);
#else
    a->vfd = -1;   /* v49: no 16 MB HDD dump during live use */
#endif
#ifdef CICAA_HOST_TEST
    a->cfd = open("aa_video.cap", O_WRONLY | O_CREAT | O_TRUNC | 0x8000, 0644);
#else
    a->cfd = -1;
#endif
    if (a->cfd >= 0 && write(a->cfd, "CICCAP01", 8) == 8) a->cbytes = 8;
    else if (a->cfd >= 0) { close(a->cfd); a->cfd = -1; }
    st("AA: session active");

    /* 4.. main loop: until 60 s of silence. v3.1: 10 ms polls while the microphone is
       active (mic_pump sends the captured PCM), 100 ms otherwise (as before). */
    g_proj = 1; g_proj_req = 0;
    for (i = 0; idle_ms < 60000; ++i) {
        int r, step = mic_active() ? 10 : 100;
        if (av_failed()) { snprintf(summary,sn,"V13 video backend failure (see log)"); break; }
        input_drain(a);
        mic_pump(a);
        hud_tick(a);                   /* hud-draw: no-op without hud.txt */
        /* v4: while a video ACK is held, poll every 2 ms so it goes out as soon as the DSP
           has shown the frame (the phone sends nothing meanwhile) */
        if (fc_pump(a)) { lg("AA video ack send failed"); break; }
        if (fc_pending()) step = 2;
        fc_report(a);
        r = read_msg(a, step);
        if (r == 0) { idle_ms += step; continue; }
        if (r < 0) { lg("AA session read rc=%d", r); break; }
        idle_ms = 0;
        if (dispatch(a, &stage, summary, sn)) break;
        if (stage >= 7 && a->vframes % 60 == 0) {
            char m[96];
            snprintf(m, sizeof m, "AA: video %lu frames %lu KB", a->vframes, a->vbytes / 1024);
            st(m);
        }
    }
out:
    hud_end(a);                        /* hud-draw: no-op without hud.txt */
    mic_end(a);
    audio_close();
    av_close();
    if (a->vfd >= 0) close(a->vfd);
    if (a->cfd >= 0) close(a->cfd);
    lg("AA stage=%d summary=%s video_frames=%lu video_bytes=%lu cap_bytes=%lu", stage, summary, a->vframes, a->vbytes, a->cbytes);
    a->ssl = 0; a->enc = 0;
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&cfg);
    mbedtls_pk_free(&key); mbedtls_x509_crt_free(&crt);
    mbedtls_ctr_drbg_free(&rng); mbedtls_entropy_free(&ent);
    return stage;
}
