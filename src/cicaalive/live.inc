/* ---------------- audio + video live loop ----------------
 * Audio: phone AAC-LC access units from ring channel 0 -> DSP M4AC stream.
 * Silent AAC frames are sent whenever the phone has no audio queued, because the
 * DSP only starts its clock on "Audio Pipe ES buffer is Full".
 * (PCM PCMA/DVDA code paths are kept but unused: the DSP refused them in the car.) */
#include "aa_aring.h"
#include "recovery.h"
#include "vtrim.h"
#include "sesslim.h"
static sl_cfg g_sl;                  /* v4.6.8: vsess.txt */
static unsigned g_sil_run;            /* v4.6.8: silent phone AUs in a row */
/* v4.6.1 start-up clock hold (E61): our clock origin is "first audio + 150 ms" (clk_at). That holds when the
 * DSP starts its clock with the video decoder (~0.2-0.5 s later, healthy logs). Car log 30.11 (20261130b, last
 * session): the decoder started only 5.4 s after the first IDR, the DSP clock started at 4.05 s on "Audio Pipe
 * ES buffer is Full" (aPipeFull=1) = 3 s after our origin, so our real-time audio was 3.3 s ahead, the audio pipe
 * stayed full, every audio packet's buffer return waited for playback and the one-frame-per-iteration loop fed
 * 1.6 video fps for the rest of the session. Now: until the DSP's first time message (0xe7 type 1, the clock
 * runs) our clock is held VT_HOLD_US after its origin (g_cadj grows), so neither audio nor video PTS run ahead
 * of a DSP that has not started; the hold ends at the first time message (fallback VT_HOLD_MAX_US). */
#define VT_HOLD_US      600000u
#define VT_HOLD_MAX_US  8000000u
#define VT_HOLD_GRACE_US 5000000u    /* review rc2: after the fallback, detectors quiet this long (audio fills the pipe) */
#define VT_HOLD_REL_US  180000u     /* at the end of a hold our clock reads this (healthy logs: DSP clock start = origin + ~177 ms) */
static uint64_t g_cadj_us;           /* main loop only; g_cadj32 = copy for the logger thread */
static vtrim_t g_vt;
static int g_vt_on = 1; static uint32_t g_vt_margin = VT_MARGIN_DEF;
static unsigned long g_feed_stalls;
#include "alat.h"
/* v4.6.1 audio latency (alat.h): config, adapted lead, trim + hole counters, ASTAT stats */
static alat_cfg g_alc;
static alat_win g_alw;
static uint32_t g_alead_cur = 200000u;           /* current audio lead (us, est.), adapted by holes */
static unsigned long g_atrims, g_atrim_au, g_aholes;
static uint64_t g_ahole_last;                    /* now_us() of the last hole (or of the last relax step) */
static uint32_t g_ahole_t, g_ahole_gen;          /* (uint32) now_us() of the first silent AU of a hole (0 = none), stream gen then */
#define AFR_US 21333u
#define PFR_SAMPLES 960u                 /* 20 ms @ 48 kHz */
#define PFR_US 20000u
enum { FMT_PCMA = 1, FMT_DVDA = 2, FMT_AAC = 3, FMT_PCMB = 4 };  /* PCMB = PCMA byteswapped (manual only) */
static const char *fmt_name(int f) { return f == FMT_PCMA ? "PCMA" : f == FMT_DVDA ? "DVDA" : f == FMT_PCMB ? "PCMB" : "M4AC"; }
static int g_fmt = FMT_AAC;
static int g_vmode;                /* 0 PTS+vlead, 1 no PTS, 2 PTS -1 (experimental) */
/* v3 (E61 DSP): keyframe refresh instead of the backlog resync. v2 car log: the only IDRs
 * after the start of a session came from our 30 s RESYNC (FIRST IDR lines), and the user saw
 * block artefacts for up to ~30 s that ended with a "refresh" = exactly that IDR; no DSP
 * error, no ring drop, no audio underflow was logged, so the damage itself is not visible
 * to us (no detection possible). AA sends no periodic IDR, so a damaged reference stays
 * until the next IDR. Now: a plain IDR request (want_idr -> libcicaa toggles video focus,
 * the phone answers with SPS/PPS + IDR) every g_idr_every us, no frame skipping, no
 * 3.5 s freeze. idr_s.txt: seconds (3..120), 0 = off. Default 10 s. */
static uint32_t g_idr_every = 0;   /* v4.1: default OFF (v4: 30 s, v3: 10 s). The damage it repaired was
   lost video frames (AA frame reassembly bug, fixed in libcicaa v4.1, which now asks for an IDR
   only when a frame is really lost). v4: v3.1 car log: every IDR request (a video
   focus toggle - the AA protocol has no other keyframe request) made the phone stop and restart
   its video stream ~0.5 s later (109 "AA video stop/start" in 20 min, each 0.5 s after the
   request) = the periodic blank/redraw the user filmed. v1/v2 had the same through their
   fresh-start/backlog resyncs (FRESH START at 7.5 s, RESYNC every 30 s). User: the 10 s refresh
   still made the picture a bit more stable (it heals damaged references; the stop/start gap
   also let the DSP backlog shrink - that part is now done by the flow control). So it stays
   as a recovery, 3x rarer. idr_s.txt: 0 = off, 3..120 s. */
static uint32_t g_guard_us = 3000000u;   /* v4: vfc.txt 3rd number (ms); 0 = off */
static uint8_t g_cfg_sent[RING_CFGMAX];
static uint32_t g_cfg_sent_n;
static uint64_t g_apts;            /* next audio PTS (us, DSP timeline) */
static unsigned long g_aframes, g_amix_media, g_amix_voice, g_aunder;
static aring_hdr *g_ar;
static unsigned long g_guards;
static struct { uint32_t rpos, gen; int primed; int16_t last; } g_ac[3];

static aring_hdr *aring_open(void)
{
    int fd = shm_open(ARING_NAME, O_RDWR | O_CREAT, 0666); void *m; aring_hdr *h;
    if (fd < 0) return 0;
    if (ftruncate(fd, (off_t)ARING_BYTES)) { close(fd); return 0; }
    m = mmap(0, ARING_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (m == MAP_FAILED) return 0;
    h = m;
    if (h->magic != ARING_MAGIC || h->chsize != ARING_CH) { memset(h, 0, sizeof *h); h->chsize = ARING_CH; h->magic = ARING_MAGIC; }
    return h;
}
/* read n bytes of channel c into out (zero-filled on underrun); returns bytes of real data */
static uint32_t aring_take(int c, uint8_t *out, uint32_t n, uint32_t prime, uint32_t maxlag)
{
    aring_hdr *h = g_ar; uint32_t w, avail, got, k = 0; uint8_t *d;
    memset(out, 0, n);
    if (!h) return 0;
    w = h->wpos[c];
    if (g_ac[c].gen != h->gen[c]) { g_ac[c].gen = h->gen[c]; g_ac[c].primed = 0; }
    avail = w - g_ac[c].rpos;
    if (avail > ARING_CH - 8192u || avail > maxlag) {       /* too far behind: keep newest 'prime' bytes */
        g_ac[c].rpos = w - (prime & ~3u); avail = w - g_ac[c].rpos;
    }
    if (!g_ac[c].primed) { if (avail < prime) return 0; g_ac[c].primed = 1; }
    d = aring_data(h, c);
    got = avail < n ? avail : n;
    while (k < got) {
        uint32_t o = (g_ac[c].rpos + k) & (ARING_CH - 1), m = ARING_CH - o;
        if (m > got - k) m = got - k;
        memcpy(out + k, d + o, m); k += m;
    }
    g_ac[c].rpos += got;
    if (got < n) { g_ac[c].primed = 0; g_aunder++; }
    return got;
}
static int16_t sat16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }
static void mix_frame(int16_t *out /* PFR_SAMPLES*2 */)
{
    static int16_t med[PFR_SAMPLES * 2]; static int16_t v1[PFR_SAMPLES / 3], v2[PFR_SAMPLES / 3];
    uint32_t gm, g1, g2, i; int voice, gain;
    gm = aring_take(0, (uint8_t *)med, sizeof med, 48000u * 4u / 10u, 48000u * 4u * 4u / 10u);   /* prime 100 ms, max lag 400 ms */
    g1 = aring_take(1, (uint8_t *)v1, sizeof v1, 16000u * 2u / 10u, 16000u * 2u * 4u / 10u);
    g2 = aring_take(2, (uint8_t *)v2, sizeof v2, 16000u * 2u / 10u, 16000u * 2u * 4u / 10u);
    voice = g1 || g2; gain = voice ? 77 : 256;               /* duck media to 30 % under voice */
    if (gm) g_amix_media++;
    if (voice) g_amix_voice++;
    for (i = 0; i < PFR_SAMPLES; i++) {
        uint32_t j = i / 3, k = i % 3; int a, b, v;
        a = (j ? v1[j - 1] : g_ac[1].last); b = v1[j]; v = a + (b - a) * (int)(k + 1) / 3;
        a = (j ? v2[j - 1] : g_ac[2].last); b = v2[j]; v += a + (b - a) * (int)(k + 1) / 3;
        out[2 * i]     = sat16(med[2 * i] * gain / 256 + v);
        out[2 * i + 1] = sat16(med[2 * i + 1] * gain / 256 + v);
    }
    g_ac[1].last = v1[PFR_SAMPLES / 3 - 1]; g_ac[2].last = v2[PFR_SAMPLES / 3 - 1];
}
static int send_audio_header(void)
{
    static const unsigned char asc[5] = {0x11, 0x90, 0x56, 0xe5, 0x00};
    if (g_fmt == FMT_AAC) {
        if (prop(121, 4, 0) || prop(121, 0x20, 0x80000004u) || prop(121, 0x21, 0x4d344143u) ||
            prop(121, 0x22, 2) || prop(121, 0x23, 48000) || prop(30, 0, 1) || data(asc, 5)) return -1;
    } else {
        uint32_t fc = g_fmt == FMT_DVDA ? 0x44564441u : 0x50434d41u;   /* DVDA : PCMA */
        if (prop(121, 4, 0) || prop(121, 0x20, 0x80000004u) || prop(121, 0x21, fc) ||
            prop(121, 0x22, 2) || prop(121, 0x23, 48000)) return -1;
    }
    lg("AUDIO HEADER %s 48k 2ch", fmt_name(g_fmt));
    return 0;
}
/* v55: one 2048-byte DVD pack: 14 pack hdr + 6 PES hdr + 8 PTS/ext + 4 private hdr + 3 LPCM hdr + 1920 PCM + padding PES */
#define PACK_BYTES (PFR_SAMPLES * 2u)   /* half a 20 ms frame: 480 stereo 16-bit samples */
static unsigned g_lpcm_fn;
static void put_ts(unsigned char *p, unsigned pre, uint64_t t)   /* 33-bit PTS, 5 bytes */
{
    p[0] = (unsigned char)(pre | ((t >> 29) & 0x0e) | 1); p[1] = (unsigned char)(t >> 22);
    p[2] = (unsigned char)(((t >> 14) & 0xfe) | 1); p[3] = (unsigned char)(t >> 7); p[4] = (unsigned char)(((t << 1) & 0xfe) | 1);
}
static int dvd_lpcm_pack(const unsigned char *pcm, uint64_t pts_us)
{
    static unsigned char pb[2048]; unsigned char *p = pb; uint64_t pts = pts_us * 9u / 100u;   /* 90 kHz, same base as prop(15) / video PTS 0 */
    uint64_t scr = pts > 18000u ? pts - 18000u : 0; unsigned plen, pad;
    memset(pb, 0xff, sizeof pb);
    /* pack header MPEG-2 */
    p[0] = 0; p[1] = 0; p[2] = 1; p[3] = 0xba;
    p[4] = (unsigned char)(0x44 | ((scr >> 27) & 0x38) | ((scr >> 28) & 3));
    p[5] = (unsigned char)(scr >> 20);
    p[6] = (unsigned char)(((scr >> 12) & 0xf8) | 4 | ((scr >> 13) & 3));
    p[7] = (unsigned char)(scr >> 5);
    p[8] = (unsigned char)(((scr << 3) & 0xf8) | 4); p[9] = 1;            /* SCR ext 0 */
    p[10] = 0x01; p[11] = 0x89; p[12] = 0xc3;                             /* mux rate 10.08 Mbps */
    p[13] = 0xf8;                                                         /* no stuffing */
    p += 14;
    /* PES private_stream_1 */
    plen = 3 + 5 + 4 + 3 + PACK_BYTES;
    p[0] = 0; p[1] = 0; p[2] = 1; p[3] = 0xbd; p[4] = (unsigned char)(plen >> 8); p[5] = (unsigned char)plen;
    p[6] = 0x81; p[7] = 0x80; p[8] = 5; put_ts(p + 9, 0x20, pts);
    p += 14;
    /* private header: substream A0, 1 frame header, first AU ptr, LPCM hdr */
    p[0] = 0xa0; p[1] = 1; p[2] = 0; p[3] = 4;
    p[4] = (unsigned char)(g_lpcm_fn++ & 0x1f); p[5] = 0x01; p[6] = 0x80;   /* 16 bit, 48 kHz, 2 ch, DRC neutral */
    p += 7;
    memcpy(p, pcm, PACK_BYTES); p += PACK_BYTES;
    pad = (unsigned)(pb + sizeof pb - p);
    if (pad >= 6) { p[0] = 0; p[1] = 0; p[2] = 1; p[3] = 0xbe; p[4] = (unsigned char)((pad - 6) >> 8); p[5] = (unsigned char)(pad - 6); }
    if (DATA_MAX - pk.dlen < sizeof pb && pkt_flush()) return -1;   /* keep each pack whole in one buffer */
    return data(pb, sizeof pb);
}
/* v56: next AAC access unit from ch0 records [u16 LE len][AU]. 0 = none (send silence). */
static unsigned long g_aac_real, g_aac_sil, g_aac_skip;
static uint32_t ar_u16(uint32_t pos) { uint8_t *d = aring_data(g_ar, 0); return d[pos & (ARING_CH - 1)] | (uint32_t)d[(pos + 1) & (ARING_CH - 1)] << 8; }
/* v4.6.1: real audio may start (>= prime AUs queued); drops all but the newest keep AUs. 1 = primed */
static int alat_start(uint32_t w)
{
    uint8_t *d = aring_data(g_ar, 0); uint32_t n, drop;
    n = alat_count(d, ARING_CH - 1u, g_ac[0].rpos, w, 4096u);
    if (n < g_alc.prime) return 0;
    drop = alat_start_drop(&g_alc, n);
    if (drop) {
        g_ac[0].rpos = alat_skip(d, ARING_CH - 1u, g_ac[0].rpos, w, drop);
        g_atrims++; g_atrim_au += drop; g_aac_skip += drop;
        lg("V4.6.1 ALAT start: %u AUs (%u ms) queued in the ring, oldest %u dropped, %u kept", (unsigned)n,
           (unsigned)(n * (ALAT_AU_US / 10u) / 100u), (unsigned)drop, (unsigned)(n - drop));
    }
    g_ac[0].primed = 1; alat_win_reset(&g_alw);
    return 1;
}
/* v4.6.1: AUs (complete records) waiting in ring channel 0 for the DSP feeder */
static uint32_t alat_ring_au(void)
{
    aring_hdr *h = g_ar;
    if (!h || h->codec0 != 2 || g_ac[0].gen != h->gen[0]) return 0;
    return alat_count(aring_data(h, 0), ARING_CH - 1u, g_ac[0].rpos, h->wpos[0], 4096u);
}
/* v4.6.1, once per feeder pass (clock running): backlog window -> trim at AU boundaries.
 * Returns the AUs waiting in the ring after it. */
static uint32_t alat_tick(uint64_t now)
{
    aring_hdr *h = g_ar; uint32_t n = alat_ring_au(), drop;
    if (!g_alc.on || !h || h->codec0 != 2 || g_ac[0].gen != h->gen[0] || !g_ac[0].primed) { alat_win_reset(&g_alw); return n; }
    drop = alat_win_step(&g_alw, &g_alc, n, now);
    if (!drop) return n;
    g_ac[0].rpos = alat_skip(aring_data(h, 0), ARING_CH - 1u, g_ac[0].rpos, h->wpos[0], drop);
    g_atrims++; g_atrim_au += drop; g_aac_skip += drop;
    lg("V4.6.1 ALAT trim: ring never below %u AUs for %u ms -> oldest %u AUs (%u ms) dropped", (unsigned)(drop + g_alc.keep),
       (unsigned)(g_alc.win_us / 1000u), (unsigned)drop, (unsigned)(drop * (ALAT_AU_US / 10u) / 100u));
    return n - drop;
}
static uint32_t aac_take(uint8_t *out, uint32_t max)
{
    aring_hdr *h = g_ar; uint32_t w, avail, len, k = 0; uint8_t *d;
    if (!h || h->codec0 != 2) return 0;
    w = h->wpos[0];
    if (g_ac[0].gen != h->gen[0]) { g_ac[0].gen = h->gen[0]; g_ac[0].rpos = w; g_ac[0].primed = 0; alat_win_reset(&g_alw); return 0; }
    avail = w - g_ac[0].rpos;
    if (avail > ARING_CH - 16384u) { g_ac[0].rpos = w; g_ac[0].primed = 0; g_aac_skip++; return 0; }   /* overrun: restart at boundary */
    if (!g_alc.on) {   /* alat.txt "off": v4.6 */
    /* lag control: keep at most ~16 KB (~0.3 s at 128 kbps... ~0.6 s at 256) queued */
    while (avail > 98304u) { len = ar_u16(g_ac[0].rpos); if (len + 2 > avail) break; g_ac[0].rpos += len + 2; avail -= len + 2; g_aac_skip++; }
    if (!g_ac[0].primed) { if (avail < 24000u) return 0; g_ac[0].primed = 1; }   /* v57b ~0.35 s cushion; was ~3 AUs of jitter cushion */
    } else if (!g_ac[0].primed) {   /* v4.6.1: start with the newest keep AUs only */
        if (!alat_start(w)) return 0;
        avail = w - g_ac[0].rpos;
    }
    /* v4.6.1: an underrun no longer re-primes (alat on): the late AUs that arrive next refill the
       DSP lead at once instead of being cut by a new start; the window trim removes what the
       silence added */
    if (avail < 2) { if (!g_alc.on) g_ac[0].primed = 0; g_aunder++; return 0; }
    len = ar_u16(g_ac[0].rpos);
    if (len + 2 > avail) { if (!g_alc.on) g_ac[0].primed = 0; g_aunder++; return 0; }
    if (!len || len > max) { g_ac[0].rpos += len + 2; return 0; }
    d = aring_data(h, 0);
    while (k < len) { uint32_t o = (g_ac[0].rpos + 2 + k) & (ARING_CH - 1), m = ARING_CH - o; if (m > len - k) m = len - k; memcpy(out + k, d + o, m); k += m; }
    g_ac[0].rpos += len + 2;
    if (len > 7 && out[0] == 0xff && (out[1] & 0xf6) == 0xf0) {   /* ADTS -> raw AU */
        uint32_t hl = (out[1] & 1) ? 7 : 9; memmove(out, out + hl, len - hl); len -= hl;
    }
    return len;
}
/* v57b: 1 if a real AU can be taken now (or no AAC stream), without consuming */
static int aac_has_au(void)
{
    aring_hdr *h = g_ar; uint32_t avail;
    if (!h || h->codec0 != 2) return 1;
    if (g_ac[0].gen != h->gen[0]) return 0;
    avail = h->wpos[0] - g_ac[0].rpos;
    if (!g_ac[0].primed) return g_alc.on ? alat_count(aring_data(h, 0), ARING_CH - 1u, g_ac[0].rpos, h->wpos[0], g_alc.prime) >= g_alc.prime : avail >= 24000u;
    return avail >= 2 && ar_u16(g_ac[0].rpos) + 2 <= avail;
}
/* v4.6.1: real audio is back after silent AUs were sent in its place (data came late) */
static void alat_hole_end(void)
{
    uint32_t us = (uint32_t)now_us() - g_ahole_t, old = g_alead_cur;
    g_ahole_t = 0;
    if (us > ALAT_HOLE_MAX_US || !g_ar || g_ar->gen[0] != g_ahole_gen) return;   /* phone paused / new stream, not jitter */
    g_aholes++; g_ahole_last = now_us();
    g_alead_cur = alat_hole(&g_alc, g_alead_cur, us);
    lg("V4.6.1 ALAT hole: no phone AU for %u ms while the DSP ran low -> silence sent; alead %u -> %u ms",
       (unsigned)(us / 1000u), (unsigned)(old / 1000u), (unsigned)(g_alead_cur / 1000u));
}
/* silent != 0: prefill silence */
static int send_audio_frame(int silent)
{
    if (prop(121, 4, 0)) return -1;
    if (!g_aframes && prop(9, 0, 0x8fa5)) return -1;
    if (prop(15, 0, (uint32_t)g_apts)) return -1;
    if (g_fmt == FMT_AAC) {
        static uint8_t au[4096]; uint32_t n = silent ? 0 : aac_take(au, sizeof au);
        if (n) { g_sil_run = sl_silent(au, n) ? g_sil_run + 1u : 0u;
                 if (data(au, n)) return -1; if (!g_aac_real++) lg("V56 first real AAC AU %u bytes: %02x %02x %02x %02x", (unsigned)n, au[0], au[1], au[2], au[3]);
                 if (g_ahole_t) alat_hole_end(); }
        else { if (data(aac_sil, sizeof aac_sil)) return -1; g_aac_sil++;
               if (!silent && g_aac_real && g_alc.on && !g_ahole_t) { g_ahole_t = (uint32_t)now_us(); if (!g_ahole_t) g_ahole_t = 1; g_ahole_gen = g_ar ? g_ar->gen[0] : 0; } }
        g_apts += AFR_US;
    } else {
        static int16_t pcm[PFR_SAMPLES * 2]; uint32_t i;
        if (silent) memset(pcm, 0, sizeof pcm); else mix_frame(pcm);
        if (g_fmt == FMT_DVDA || g_fmt == FMT_PCMB) for (i = 0; i < PFR_SAMPLES * 2; i++) { uint16_t x = (uint16_t)pcm[i]; pcm[i] = (int16_t)((x >> 8) | (x << 8)); }
        if (g_fmt == FMT_DVDA) {   /* v55: DVD-Video LPCM packs (CheckForAudioPack: BA pack + BD PES + substream A0) */
            uint32_t h;
            for (h = 0; h < 2; h++) if (dvd_lpcm_pack((const unsigned char *)pcm + h * PACK_BYTES, g_apts + h * (PFR_US / 2))) return -1;
        } else if (data((const unsigned char *)pcm, sizeof pcm)) return -1;
        g_apts += PFR_US;
    }
    g_aframes++;
    return 0;
}

/* v4.4A: the v4.3 "repeat frames" (generated all-P_Skip reference P slices + frame_num of every
 * phone slice rewritten in place) are REMOVED. The phone's frames now reach the DSP byte for byte
 * as received (tools/open/test/passthrough_check.py checks that live.inc never writes into them).
 * Reason: they made the decoder's reference chain depend on how this DSP handles a slice type no
 * real encoder sends; AA sends an IDR only after a video focus toggle, so any reference the DSP
 * got wrong would stay wrong (static areas never re-coded) until the next restart. Not proven to
 * be the v4.3 artefact source (no DSP decoder message at debug level 1), but not needed either:
 * the v4.2 "freeze" chain started with the latency GUARD firing on sparse frames (fixed below).
 * Known limit again (as v4.2): with a static screen the DSP shows a frame only after ~5 newer
 * ones arrived. */
/* ---------------- ring reader ---------------- */
static ring_hdr *ring_open(void)
{
    int fd = shm_open(RING_NAME, O_RDWR | O_CREAT, 0666); void *m; ring_hdr *r;
    if (fd < 0) return 0;
    if (ftruncate(fd, (off_t)RING_BYTES)) { close(fd); return 0; }
    m = mmap(0, RING_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (m == MAP_FAILED) return 0;
    r = m;
    if (r->magic != RING_MAGIC) { memset(r, 0, sizeof *r); r->size = RING_DATA; r->magic = RING_MAGIC; }
    return r;
}

/* v4.6.1 ASTAT (every 5 s while the DSP clock runs): where the media audio waits, in ms.
 *  ring   = AUs waiting in ring channel 0 (min/max of the feeder passes) x 21.3 ms
 *  dsp    = audio PTS already sent minus the play position we assume (clock = first audio + 150 ms)
 *  clkoff = DSP "Clk Start" text arrival minus that assumed clock (only with dspdbg.txt >= 60, +-50 ms)
 *  est    = ring + dsp + clkoff (clkoff 0 if unknown): phone AU arrival -> DSP output, without the
 *           DSP's own decode/output buffer (not visible to us). vdelay = video STAT delay, for reference. */
static struct { uint64_t t; uint32_t rmin, rmax; int32_t dmin, dmax; unsigned long holes, trims, au, sil, real, under; int have; } g_ast;
/* play_us = the play position the feeder assumes (now - clock origin), clk0_us = that origin */
static void alat_stat(uint64_t now, uint64_t alead, uint32_t n, uint64_t play_us, uint64_t clk0_us)
{
    int32_t dl = (int32_t)((int64_t)g_apts - (int64_t)play_us) / 1000, co = 0;
    if (!g_ast.have) { memset(&g_ast, 0, sizeof g_ast); g_ast.have = 1; g_ast.t = now; g_ast.rmin = n; g_ast.dmin = g_ast.dmax = dl;
        g_ast.holes = g_aholes; g_ast.trims = g_atrims; g_ast.au = g_atrim_au; g_ast.sil = g_aac_sil; g_ast.real = g_aac_real; g_ast.under = g_aunder; }
    if (n < g_ast.rmin) g_ast.rmin = n;
    if (n > g_ast.rmax) g_ast.rmax = n;
    if (dl < g_ast.dmin) g_ast.dmin = dl;
    if (dl > g_ast.dmax) g_ast.dmax = dl;
    if (now - g_ast.t < 5000000u) return;
    if (!g_ahole_last) g_ahole_last = now;
    {   uint32_t o = g_alead_cur; g_alead_cur = alat_relax(&g_alc, g_alead_cur, now - g_ahole_last);
        if (g_alead_cur != o) { g_ahole_last = now; lg("V4.6.1 ALAT relax: no hole for 60 s, alead %u -> %u ms", (unsigned)(o / 1000u), (unsigned)(g_alead_cur / 1000u)); } }
    if (g_dsp_clkstart32) co = (int32_t)(g_dsp_clkstart32 - (uint32_t)clk0_us) / 1000;
    lg("ASTAT ring=%u/%u AUs (%u/%u ms) dsp=%d/%d ms clkoff=%d%s est=%d ms alead=%u ms | trims=%lu dropped=%lu AUs holes=%lu sil=%lu real=%lu under=%lu (5 s) | vdelay=%d ms alat=%s",
       (unsigned)g_ast.rmin, (unsigned)g_ast.rmax, (unsigned)(g_ast.rmin * (ALAT_AU_US / 10u) / 100u), (unsigned)(g_ast.rmax * (ALAT_AU_US / 10u) / 100u),
       (int)g_ast.dmin, (int)g_ast.dmax, (int)co, g_dsp_clkstart32 ? "" : "(?)",
       (int)(g_ast.rmax * (ALAT_AU_US / 10u) / 100u) + (int)g_ast.dmax + (int)co, (unsigned)(alead / 1000u),
       g_atrims - g_ast.trims, g_atrim_au - g_ast.au, g_aholes - g_ast.holes, g_aac_sil - g_ast.sil, g_aac_real - g_ast.real, g_aunder - g_ast.under,
       (int)(g_delay_last / 1000), g_alc.on ? "on" : "off(v4.6)");
    g_ast.have = 0;
}
/* v4.6.1: start of a DSP session: audio lead to use, per-session state reset */
static uint64_t alat_session_begin(void)
{
    g_ast.have = 0; g_dsp_clkstart32 = 0; g_ahole_t = 0; alat_win_reset(&g_alw);
    return g_alc.on ? g_alead_cur : ALAT_LEGACY_ALEAD;
}
/* v4.6.1: alat.txt, once per cicaalive run */
static void alat_load(void)
{
    char b[64]; int n = 0; FILE *fp = fopen(AAP_ALAT_TXT, "r");
    b[0] = 0;
    if (fp) { n = (int)fread(b, 1, sizeof b - 1, fp); fclose(fp); if (n < 0) n = 0; b[n] = 0; }
    alat_parse(fp ? b : 0, &g_alc);
    g_alead_cur = g_alc.alead_us;
    lg("V4.6.1 audio latency %s: alead %u ms (max %u), prime %u AUs, keep %u AUs, trim when > %u AUs for %u ms%s",
       g_alc.on ? "ON" : "OFF (alat.txt off = v4.6: 24000 B cushion, alead 300 ms)", (unsigned)(g_alc.alead_us / 1000u),
       (unsigned)(g_alc.alead_max_us / 1000u), (unsigned)g_alc.prime, (unsigned)g_alc.keep, (unsigned)(g_alc.keep + g_alc.over),
       (unsigned)(g_alc.win_us / 1000u), fp ? " (alat.txt)" : "");
}
static void rec_load(rec_state *st);
static void rec_save(const rec_state *st);
static long mono_s(void);
static long g_paused_until;        /* v4.5.1: recovery paused until (mono s), set by live_session */
/* one DSP session with format g_fmt. 0 normal end, 1 error, 2 audio format refused (try next), 3 planned change (v4.6.8) */
static int live_once(ring_hdr *r, uint32_t vlead)
{
    uint32_t cfg_gen = 0; int have_hdr = 0, waiting_idr = 1, rc = 0, prefilled = 0, dbg_low = 0;
    uint64_t alead = 300000u, last_idr_req = now_us(), last_stat = 0, clk_at = 0, last_refresh = 0; unsigned long frames = 0, bytes = 0, skipped = 0;
    int wedge_s = 0, healthy_s = 0, healthy_done = 0; long last_pause_log = 0;
    int hold = 0, feed_s = 0, have_last_pts = 0; uint32_t last_pts = 0, lag_max = 0;   /* v4.6.1 */
    uint64_t last_guard = 0, last_v4 = 0; unsigned long v4_frames = 0, v4_shown = 0, v4_bytes = 0; uint32_t v4_in = r->frames_in;
    unsigned char *rbuf = (unsigned char *)(r + 1);
    pid_t parent = getppid(); uint64_t sess_t0 = now_us();
    d.h = d.dbg = d.cmd = d.strm = 0; d.have_mem = 0;
    d.buf_back = d.started = d.stopped = d.errors = d.fatal = 0; d.mra = 0;
    g_clk = 0; g_afull = 0; g_resync = 0; g_apts = 0; g_aframes = 0; g_drain_since = 0; g_delay_last = 0; g_cfg_sent_n = 0;
    g_cadj_us = 0; g_cadj32 = 0; g_sil_run = 0; g_t1_seen = 0; g_t1_dump = 0; g_dsum_ms = 0; g_dn = 0; g_lat_sum_ms = 0; g_lat_n = 0; g_lat_last_us = 0;
    vt_reset(&g_vt, g_vt_on && g_e61dsp && g_vmode == 0, g_vt_margin);
    memset(g_ac, 0, sizeof g_ac);
    if (g_ar) { int c; for (c = 0; c < 3; c++) { g_ac[c].rpos = g_ar->wpos[c]; g_ac[c].gen = g_ar->gen[c]; } }
    r->rpos = r->wpos; r->want_idr = IDR_R_SESSION;
    fq_done_all(r->fc_put); r->fc_ver = RING_FC_VER;   /* v4: report shown frames to libcicaa */
    g_shown_last_us = (uint32_t)now_us(); g_shown_ms_last = 0xffffffffu;
    dsp_cls_reset();
    alead = alat_session_begin();       /* v4.6.1: alat.txt lead (adapted value kept for the cicaalive run) */
    lg("=== DSP session audio=%s ===", fmt_name(g_fmt));
    if (dsp_open() || dsp_start()) { lg("DSP init failed"); dsp_close(); return 1; }
    pkt_reset();
    while (!stop_requested() && !d.fatal) {
        uint32_t rp, wp; ring_rec h; uint64_t now;
        if (getppid() != parent) { lg("parent gone -> exit"); break; }
        rp = r->rpos; wp = r->wpos; now = now_us();
        {   /* v4.6.8: new DSP session before the DSP's frame limit, by choice and not by a stall (sesslim.h) */
            int due = sl_due(&g_sl, frames, now - sess_t0, g_ar && ((g_ar->active[0] && g_sil_run < SL_SIL_AUS) || g_ar->active[1]));
            if (due) {
                lg("V468 PLANNED session change: %lu frames, %u s, %s", frames, (unsigned)((now - sess_t0) / 1000000u),
                   due == 1 ? g_sil_run >= SL_SIL_AUS ? "silence in the music" : "no music or voice" : "limit close");
                sl_done(&g_sl); rc = 3; break;
            }
        }
        if (g_resync) {                    /* fresh start / backlog watchdog (cicaalive.c) */
            /* Header again and skip frames until an IDR, but do NOT ask for the IDR yet:
               backlog_watch() requests it once the DSP has shown everything sent before
               now, so the IDR does not queue up behind the old backlog. Fallback: the
               periodic re-request below fires 2.8 s from now. */
            g_resync = 0; cfg_gen = 0; waiting_idr = 1;
            last_idr_req = now - 200000u;
            g_drain_since = (uint32_t)now ? (uint32_t)now : 1u;
            lg("RESYNC: drain backlog, IDR request delayed");
        }
        /* 1.0.1: debug level 10 is only needed to see the clock start (~11 msgs/s cost
           DSP cycles). 1 s after the clock runs, drop it to 1 (events/errors still arrive
           as 0xe7 messages). Each new session re-opens the DSP at level 10.
           1.0.2: with logs ON (g_log open) the level stays at 10 for full diagnostics. */
        /* v2: the same with logs ON (v1 kept level 10 while logging; the DSP then had more
           work exactly in the sessions that showed no picture). dbg100 keeps its own rule. */
        if (!g_dbg_keep && g_dbglvl <= 10 && g_clk && !dbg_low && now > g_clk_us && now - g_clk_us > 1000000u) {
            unsigned char lvl[4] = {1, 0, 0, 0};
            dbg_low = 1; send_cmd("SetDbgLvl(low)", 0x82, lvl, 4);
        }
        /* v2 E61 DSP: the clock is taken as running 150 ms after the first audio frame. */
        if (g_e61dsp && !g_clk && clk_at && now >= clk_at) {
            g_clk_us = clk_at; g_clk = 1; lg("E61 DSP clock -> live PTS");
        }
        /* v4.6.1 start-up clock hold (see top). hold: 0 not yet, 1 holding, 2 done,
           3 = released by the fallback, waiting for the DSP clock (review rc2, see below) */
        if (g_e61dsp && g_clk && hold != 2) {
            uint64_t el = now > g_clk_us ? now - g_clk_us : 0;
            if (g_t1_seen) {
                /* end of a real hold: put our clock where it is in a healthy session when the DSP clock starts.
                   Audio already sent ahead (<= hold + alead) simply waits; video PTS stay increasing (vt_pts). */
                if (hold == 1 && el > VT_HOLD_REL_US + g_cadj_us) { g_cadj_us = el - VT_HOLD_REL_US; g_cadj32 = (uint32_t)g_cadj_us; }
                if (hold) lg("V461 CLOCK HOLD end: DSP time message after %u ms%s, our clock moved by %u ms",
                    (unsigned)(el / 1000u), hold == 3 ? " (after the fallback)" : "", (unsigned)(g_cadj_us / 1000u));
                else lg("V461 CLOCK HOLD not needed: DSP clock running %u ms after our origin", (unsigned)(el / 1000u));
                hold = 2;
            } else if (hold == 3) {
                /* review rc2: no DSP clock even with the audio running again -> the DSP is really stuck: the
                   STALL / WEDGED detectors take over (age counts from the session start, so STALL fires at once) */
                if (el > VT_HOLD_MAX_US + VT_HOLD_GRACE_US) { lg("V461 CLOCK HOLD: still no DSP time message %u ms after our origin -> stall detectors on", (unsigned)(el / 1000u)); hold = 2; }
            } else if (el > VT_HOLD_MAX_US) {
                /* review rc2: rc1 set hold = 2 here, which re-armed the STALL detector with g_shown_last_us still at
                   the session start and > 8 frames queued -> "DSP STALL kind 1" + DSP REBOOT in the same iteration,
                   before the released audio could fill the pipe and start the DSP clock (30.11: ~2.4 s of audio
                   needed). Now the detectors stay quiet VT_HOLD_GRACE_US longer (FEED STALL still works). */
                lg("V461 CLOCK HOLD end: NO DSP time message (fallback) after %u ms, audio released, our clock moved by %u ms",
                   (unsigned)(el / 1000u), (unsigned)(g_cadj_us / 1000u));
                hold = 3;
            } else if (el > VT_HOLD_US + g_cadj_us) {
                if (!hold) lg("V461 CLOCK HOLD start: no DSP time message %u ms after our clock origin -> audio/video PTS held", (unsigned)(el / 1000u));
                hold = 1; g_cadj_us = el - VT_HOLD_US; g_cadj32 = (uint32_t)g_cadj_us;
            }
        }
        /* 1.0.3 diagnostic "dbg100": level 100 shows the DSP's per-frame PTS math
           ("Property video 45k pts", "Vid Late ... ref,a,v"). It floods, so only for
           the first 8 s of the clock, then back to 10. */
        if (!g_dbg_keep && g_log && g_dbglvl > 10 && g_clk && !dbg_low && now - g_clk_us > 8000000u) {
            unsigned char lvl[4] = {10, 0, 0, 0};
            dbg_low = 1; send_cmd("SetDbgLvl(10)", 0x82, lvl, 4);
        }
        if (g_clk && prefilled && now >= g_clk_us + g_cadj_us) {          /* audio at real-time rate, lead alead */
            int na = 0; uint64_t aclk = now - g_clk_us - g_cadj_us;   /* v4.6.1: clock hold */
            while (g_apts < aclk + alead && na < 40) {
                /* v57b: no real AU yet -> wait while DSP still has >80 ms queued (no silence holes / drift)
                   v4.6.1: floor = min(80 ms, alead/2) (alat.h) */
                if (g_fmt == FMT_AAC && g_aac_real && !aac_has_au() && g_apts > aclk + alat_floor_us(&g_alc, (uint32_t)alead)) break;
                if (send_audio_frame(0)) { rc = 1; break; } na++; }
            if (rc) break;
            if (na && pkt_flush()) { rc = 1; break; }
            if (g_fmt == FMT_AAC) { alat_stat(now, alead, alat_tick(now), aclk, g_clk_us + g_cadj_us); if (g_alc.on) alead = g_alead_cur; }
        }
        if (r->cfg_len && r->cfg_gen != cfg_gen) {          /* new SPS/PPS */
            uint8_t cfg[RING_CFGMAX]; uint32_t n = r->cfg_len, g = r->cfg_gen;
            if (n <= RING_CFGMAX) {
                memcpy(cfg, r->cfg, n); cfg_gen = g;
                /* v3 E61: the phone repeats the same SPS/PPS with every requested IDR; a new
                   stream header mid-stream is not needed then (and skipping until the IDR
                   would drop frames), so only a changed configuration is sent again */
                if (g_e61dsp && have_hdr && n == g_cfg_sent_n && !memcmp(cfg, g_cfg_sent, n)) {
                    /* same stream: nothing to do, the IDR follows as a normal frame */
                } else {
                    if (send_header(cfg, n, r->width ? r->width : 800, r->height ? r->height : 480) || pkt_flush()) { rc = 1; break; }
                    have_hdr = 1; waiting_idr = 1;
                    memcpy(g_cfg_sent, cfg, n); g_cfg_sent_n = n;
                }
            }
        }
        if (g_e61dsp && g_idr_every && g_clk && have_hdr && !waiting_idr && frames > 0 &&
            now - (last_refresh ? last_refresh : g_clk_us) > g_idr_every) {
            last_refresh = now; r->want_idr = IDR_R_REFRESH;
            if (g_log) lg("IDR refresh (every %u s)", (unsigned)(g_idr_every / 1000000u));
        }
        /* v4.1 stall: clock running, more than 12 frames queued (DSP depth is ~5), but the DSP
           has shown nothing for a while (v4 car log: q 16 -> 49 with no time message at all).
           v4.4A: the age is taken with a FRESH clock and never negative (rec_age_us): `now` is
           sampled before the audio pkt_flush, the dspipc callback writes g_shown_last_us
           meanwhile, and v4.3 computed (uint32_t)now - g_shown_last_us < 0 = "4294953 ms"
           -> 16 bogus ages, 14 of them with the DSP showing 23-25 fps = the v4.3 restart loop.
           Threshold 2 -> 3 s. */
        /* v4.6.1: 2.5 s and > 8 queued (the DSP's own pipeline holds ~6, stall log 30.11), was 3 s / > 12 */
        if (g_clk && hold != 1 && hold != 3 && frames > 0 && r->fc_dspq > 8 && now - g_clk_us > 3000000u) {   /* not while the DSP clock has not started */
            uint32_t age = rec_age_us((uint32_t)now_us(), g_shown_last_us);
            if (age > 2500000u && mono_s() < g_paused_until) {   /* v4.5.1: keep the session (audio) */
                if (mono_s() - last_pause_log >= 10) { last_pause_log = mono_s();
                    lg("V4.5 RECOVERY PAUSED: DSP STALL (nothing shown for %u ms, %u frames queued) ignored, retry in %ld s",
                       (unsigned)(age / 1000u), (unsigned)r->fc_dspq, g_paused_until - mono_s()); }
            } else if (age > 2500000u) {
                lg("V4.4 DSP STALL: nothing shown for %u ms, %u frames queued", (unsigned)(age / 1000u), (unsigned)r->fc_dspq);
                if (!g_stalled) g_stalled = 1;
                rc = 1; break;
            }
        }
        /* v4 latency guard (safety net if the phone ignores the ACK window): the oldest frame
           the DSP has not shown is older than g_guard_us although the DSP keeps reporting
           shown frames -> skip to a fresh IDR (one redraw), at most every 30 s.
           v4.4A: only with a real backlog (> 12 frames queued). v4.2 car log 198.4 s: it fired
           with 6 frames queued only because the phone sent 0-5 fps (static map, the DSP holds
           its last ~5 frames) -> header resend + skip until IDR + phone video restart, then the
           "nothing shown" stall and the 1/s state that lasted until the CIC restart. */
        if (g_e61dsp && g_guard_us && g_clk && !waiting_idr && !g_drain_since && r->fc_dspq > 12 &&
            now - g_clk_us > 6000000u && now - last_guard > 30000000u &&
            rec_age_us((uint32_t)now_us(), g_shown_last_us) < 1000000u && fq_oldest_age() > g_guard_us) {
            last_guard = now; g_resync = 1; g_guards++;
            lg("V4 GUARD: DSP %u ms behind (%u frames queued) -> skip to a new IDR", (unsigned)(fq_oldest_age() / 1000u), (unsigned)r->fc_dspq);
        }
        if (now - last_v4 >= 1000000u) {      /* v4: once per second, exact timing */
            unsigned long sent = frames - v4_frames, shown = g_shown_total - v4_shown;
            uint32_t span = (uint32_t)(now - last_v4);
            /* v4.3 wedge: v4.2 car log, every session after the freeze (also after closing AA
               on the phone): 15-16 real frames/s sent, DSP time messages ~1/s (shown 0.9 fps)
               for minutes, until a CIC restart (= the plugin's DSP reboot at the first AA
               start). Healthy sessions show what is sent (4.9 in -> 4.9 shown, 25 -> 24.9). */
            /* v4.5.1: rec_wedge_second = sent >= 5 && shown*4 <= sent (v4.4B rule). The v4.3 rule
               (sent >= 8 && shown <= 2) is blind since v4.5 paces a non-showing DSP to ~6.7 fps. */
            if (last_v4 && g_clk && hold != 1 && hold != 3 && now - g_clk_us > 4000000u && span < 3000000u && rec_wedge_second(sent, shown)) wedge_s++;
            else wedge_s = 0;
            if (wedge_s >= 3 && mono_s() < g_paused_until) {
                if (mono_s() - last_pause_log >= 10) { last_pause_log = mono_s();
                    lg("V4.5 RECOVERY PAUSED: DSP WEDGED (%lu sent, %lu shown) ignored, retry in %ld s", sent, shown, g_paused_until - mono_s()); }
            } else if (wedge_s >= 3) {
                lg("V4.3 DSP WEDGED: %lu frames sent, %lu shown in the last second (3 s in a row)", sent, shown);
                g_stalled = 3; rc = 1; break;
            }
            /* v4.5.1: REC_HEALTHY_S good seconds in a row end a recovery series (and a pause) */
            if (last_v4 && g_clk && span < 3000000u) {
                int hs = rec_healthy_second(sent, shown, (unsigned)r->fc_dspq);
                if (hs == 0) healthy_s = 0; else if (hs > 0) healthy_s++;
                if (healthy_s >= REC_HEALTHY_S && !healthy_done) {
                    rec_state st; healthy_done = 1;
                    rec_load(&st);
                    if (st.n || st.nreb || st.paused_until) {
                        lg("V4.5 DSP healthy %d s: recovery series reset%s", healthy_s, st.paused_until ? ", pause ended" : "");
                        rec_healthy(&st); rec_save(&st);
                    }
                    g_paused_until = 0;
                }
            }
            /* v4.6.1 FEED STALL: frames wait in OUR ring (arrival -> send > 2 s) two seconds in a row, i.e. the
               DSP takes data too slowly (30.11: 1.6 fps fed, delay +1 s/s, iDrive dead, no other detector fired:
               dspq 6, shown = sent). -> new DSP session (no reboot: the DSP itself works). */
            if (last_v4 && g_clk && now - g_clk_us > 4000000u && span < 3000000u && lag_max > 2000000u) feed_s++;
            else feed_s = 0;
            if (feed_s >= 2) {
                lg("V461 FEED STALL: frames wait %u ms in the ring before the DSP takes them (%lu sent in the last second) -> new DSP session",
                   (unsigned)(lag_max / 1000u), sent);
                g_feed_stalls++; g_stalled = 5; rc = 1; break;
            }
            {   /* v4.6.1 vtrim: one second of delay samples (logger thread) */
                int32_t ds = g_dsum_ms; uint32_t dn = g_dn; int vr; unsigned long fl = r->fc_dspq;
                g_dsum_ms = 0; g_dn = 0;
                vr = vt_second(&g_vt, dn ? (int32_t)(ds / (int32_t)dn) * 1000 : 0, dn,
                               last_v4 && span < 3000000u && sent * 10u >= 15u * span / 100000u && rec_healthy_second(sent, shown, (unsigned)fl) > 0);
                if (vr == 1) lg("V461 VTRIM calibrated: base delay %d ms -> target trim %u ms (margin %u ms)", (int)(g_vt.base_us / 1000), (unsigned)(g_vt.target_us / 1000u), (unsigned)(g_vt.margin_us / 1000u));
                if (vr == 2) lg("V461 VTRIM LATE: mean delay %d ms > base %d + %d ms -> trim back to %u ms (late #%d)%s",
                                dn ? (int)(ds / (int32_t)dn) : 0, (int)(g_vt.base_us / 1000), VT_LATE_US / 1000, (unsigned)(g_vt.trim_us / 1000u), g_vt.lates,
                                g_vt.phase == VT_DISABLED ? " -> trim OFF for this DSP session" : "");
            }
            if (g_log) lg("V461 LAT send->shown avg=%u last=%u ms | ring lag max=%u ms | trim=%u ms",
                          g_lat_n ? (unsigned)(g_lat_sum_ms / g_lat_n) : 0, (unsigned)(g_lat_last_us / 1000u), (unsigned)(lag_max / 1000u), (unsigned)(g_vt.trim_us / 1000u));
            g_lat_sum_ms = 0; g_lat_n = 0; lag_max = 0;
            if (g_log) lg("V4 VID in=%u.%u fps sent=%u.%u shown=%u.%u fps dspq=%u oldest=%u ms delay=%d ms kB=%lu",
               (unsigned)((r->frames_in - v4_in) * 10000000ull / span / 10), (unsigned)((r->frames_in - v4_in) * 10000000ull / span % 10),
               (unsigned)(sent * 10000000ull / span / 10), (unsigned)(sent * 10000000ull / span % 10),
               (unsigned)(shown * 10000000ull / span / 10), (unsigned)(shown * 10000000ull / span % 10),
               (unsigned)r->fc_dspq, (unsigned)(fq_oldest_age() / 1000u), (int)(g_delay_last / 1000), (bytes - v4_bytes) / 1024);
            last_v4 = now; v4_frames = frames; v4_shown = g_shown_total; v4_in = r->frames_in; v4_bytes = bytes;
        }
        if (now - last_stat > 5000000u) {
            last_stat = now;
            lg("V461 STAT vtrim phase=%d base=%d ms target=%u ms trim=%u ms lates=%d | clock hold %u ms | feed_stalls=%lu",
               g_vt.phase, (int)(g_vt.base_us / 1000), (unsigned)(g_vt.target_us / 1000u), (unsigned)(g_vt.trim_us / 1000u), g_vt.lates,
               (unsigned)(g_cadj_us / 1000u), g_feed_stalls);
            lg("STAT frames=%lu bytes=%lu skipped=%lu ring_in=%u ring_drop=%u dsp_err=%d delay=%d ms | audio %s fr=%lu media=%lu voice=%lu under=%lu aw=%u/%u/%u act=%u%u%u | aac codec=%u real=%lu sil=%lu skip=%lu | v4 shown=%lu dspq=%u guards=%lu",
               frames, bytes, skipped, (unsigned)r->frames_in, (unsigned)r->frames_drop, d.errors, (int)(g_delay_last / 1000), fmt_name(g_fmt),
               g_aframes, g_amix_media, g_amix_voice, g_aunder,
               g_ar ? (unsigned)g_ar->wpos[0] : 0, g_ar ? (unsigned)g_ar->wpos[1] : 0, g_ar ? (unsigned)g_ar->wpos[2] : 0,
               g_ar ? (unsigned)g_ar->active[0] : 0, g_ar ? (unsigned)g_ar->active[1] : 0, g_ar ? (unsigned)g_ar->active[2] : 0,
               g_ar ? (unsigned)g_ar->codec0 : 0, g_aac_real, g_aac_sil, g_aac_skip, g_shown_total, (unsigned)r->fc_dspq, g_guards);
        }
        if (rp == wp) {
            if (waiting_idr && now - last_idr_req > 3000000u) { r->want_idr = IDR_R_WAIT; last_idr_req = now; }
            usleep(2000); continue;
        }
        if (r->size - rp < sizeof h) { r->rpos = 0; continue; }
        memcpy(&h, rbuf + rp, sizeof h);
        if (h.kind == REC_WRAP) { r->rpos = 0; continue; }
        if (h.kind != REC_FRAME || h.len > r->size / 2) { lg("ring corrupt kind=%u len=%u; resync", (unsigned)h.kind, (unsigned)h.len); r->rpos = r->wpos; fq_done_all(r->fc_put); waiting_idr = 1; continue; }
        if (!have_hdr || (waiting_idr && !h.idr)) { skipped++; fq_done_all(h.seq); }
        else {
            uint32_t pts = (g_clk && h.pts_us > g_clk_us + g_cadj_us) ? (uint32_t)(h.pts_us - g_clk_us - g_cadj_us) + vlead : 0;
            {   uint32_t lag = rec_age_us((uint32_t)now_us(), (uint32_t)h.pts_us); if (lag > lag_max) lag_max = lag; }
            if (frames > 0 && g_vmode == 0 && g_clk) {     /* v4.6.1: trim + strictly increasing PTS */
                pts = vt_pts((int64_t)pts, vt_frame(&g_vt), last_pts, have_last_pts);
                last_pts = pts; have_last_pts = 1;
            }
            if (frames == 0) { if (prop(121, 3, 0) || prop(9, 0, 0x8fa5) || prop(14, 0, 0)) { rc = 1; break; } }
            else if (g_vmode == 1 && g_clk) { if (prop(121, 3, 0)) { rc = 1; break; } }          /* free-run: no PTS */
            else if (prop(121, 3, 0) || prop(14, 0, g_vmode == 2 && g_clk ? 0xffffffffu : pts)) { rc = 1; break; }
            if (video_data(rbuf + rp + sizeof h, h.len) || pkt_flush()) { rc = 1; break; }
            fq_push(h.seq, (frames == 0 || (g_vmode == 1 && g_clk)) ? 0u : pts / 1000u);
            if (waiting_idr) lg("FIRST IDR sent len=%u", (unsigned)h.len);
            if (!g_clk && !prefilled && g_e61dsp) {
                /* v2, E61 4.6.11 DSP image (2026684 B): it never prints "StartRefClk" /
                   "Audio Pipe ES buffer is Full" (v1 car logs, dbg level 10, 5 sessions), but
                   its audio clock runs right away: the first "Audio output underflow" came
                   8.23-8.28 s after the first audio frame in every session, with 8.106 s of
                   audio queued -> playback starts ~0.15 s after the first audio frame. v1
                   waited 4.2 s (8 s silence prefill + 2 s wait), took that as clock start (4 s
                   too late: every frame was late) and fed 4 s of piled-up video at once; the
                   decoder was created only then (CreateDecoder ~0.2 s after PREFILL). Now:
                   alead of silence, clock = first audio + 150 ms, video keeps flowing. */
                uint64_t t_first = now_us();
                prefilled = 1;
                if (send_audio_header()) { rc = 1; break; }
                while (g_apts < alead) if (send_audio_frame(1)) { rc = 1; break; }
                if (rc || pkt_flush()) { rc = 1; break; }
                clk_at = t_first + 150000u;
                lg("E61 PREFILL %u ms silence, clock in 150 ms", (unsigned)(g_apts / 1000));
            }
            if (!g_clk && !prefilled) {
                uint64_t tw;
                prefilled = 1;
                /* audio prefill (silence) until audio pipe full / clock start (cap 8 s PTS) */
                if (send_audio_header()) { rc = 1; break; }
                while (!g_clk && !d.fatal && g_apts < 8000000u && !stop_requested()) {
                    int k;
                    for (k = 0; k < 10; k++) if (send_audio_frame(1)) { rc = 1; break; }
                    if (rc || pkt_flush()) { rc = 1; break; }
                    if (g_afull) usleep(20000);
                }
                tw = now_us();
                while (!g_clk && !d.fatal && now_us() - tw < 2000000u) usleep(20000);
                lg("PREFILL AUDIO %s frames=%lu apts=%u ms afull=%d clock=%d fatal=%d errors=%d rc=%d", fmt_name(g_fmt), g_aframes,
                   (unsigned)(g_apts / 1000), g_afull, g_clk, d.fatal, d.errors, rc);
                if (!g_clk) {
                    if (g_fmt != FMT_AAC) { lg("audio %s refused (no clock) -> next format", fmt_name(g_fmt)); rc = 2; break; }
                    if (rc) break;
                    g_clk_us = now_us(); g_clk = 1; lg("no clock msg -> assume started now");
                }
            }
            waiting_idr = 0; frames++; bytes += h.len;
        }
        __asm__ __volatile__("" ::: "memory");
        r->rpos = (rp + (uint32_t)((sizeof h + h.len + 3) & ~3u)) % r->size;
    }
    r->fc_ver = 0; fq_done_all(r->fc_put);
    lg("LIVE end stop=%d fatal=%d frames=%lu bytes=%lu skipped=%lu rc=%d", stop_requested(), d.fatal, frames, bytes, skipped, rc);
    dsp_close();
    return rc;
}

/* live_once until stopped: a fatal DSP error (see on_cmd) starts a new DSP session
 * instead of ending cicaalive, so the picture comes back by itself. */
/* v4.1: a DSP that stops taking (buffer return timeout) or showing frames (no time
 * message for 2 s with frames queued) no longer ends in a permanent freeze. v4 car log:
 * after such a stall every new DSP session took ~120 frames (~1.1 MB) and then timed out
 * again, also after reconnecting AA - a new dspipc session alone does not revive it.
 * So: 1st stall -> new DSP session; another stall within 60 s -> DSP reboot through
 * "dspload reset" (same as the plugin does before every AA start, patched image stays
 * linked), then a new session. At most 3 reboots per cicaalive run.
 * Guess (not tested in the car): that the DSP reboot while the video route is up brings
 * the picture back without the plugin redoing the route. */
int spawnl(int, const char *, const char *, ...);
pid_t waitpid(pid_t, int *, int);
static int dsp_reset(void)
{
    int pid, st = -1, i;
    pid = spawnl(1 /* P_NOWAIT, as libcicaa/plugin */, AAP_DSPLOAD, AAP_DSPLOAD, "reset", AAP_DSP_IMG, (char *)0);
    if (pid <= 0) { lg("DSP RESET spawn failed"); return -1; }
    for (i = 0; i < 100 && waitpid(pid, &st, 0x0040 /* WNOHANG */) != pid; i++) usleep(100000);
    lg("DSP RESET (dspload reset) status=%d", st);
    sleep(1);
    return st == 0 ? 0 : -1;
}
/* v4.3: every stall rebooted the DSP at once (v4.2: the reboot needed 2 stalls within 60 s in
 * ONE cicaalive run and never fired). Kinds: 1 nothing shown for 3 s with > 12 frames queued,
 * 2 DSP stopped taking data (buffer return timeout), 3 shown <= 2/s while >= 8/s are sent,
 * 4 DSP stream error (AVP_EVENT_ERROR).
 * v4.4A: v4.3 car log = 22 recoveries in 115 s (14 of them false, see live_once), each one a
 * DSP session restart + IDR request = the phone restarts its video (flat IDR + repaint).
 * Now every recovery goes through rec_decide() (recovery.h): series of stalls closer than
 * 120 s wait 0, 2, 5, 10 s before the next DSP session. v4.5: stalls (kinds 1-3) ALWAYS reboot
 * the DSP (a new session alone never revived one); a reboot less than 10 s after the previous
 * one waits for that instead of opening a plain session. Waits <= 10 s (DSP closed = no audio),
 * state shared by all cicaalive runs in /dev/shmem/aap.dsprec ("last last_reboot n").
 * Every new DSP session starts with the header and skips all frames until a REAL phone IDR
 * (waiting_idr, rpos = wpos, want_idr), also after a reboot: nothing is decoded without it. */
#define AAP_DSPREC "/dev/shmem/aap.dsprec"
static long mono_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long)t.tv_sec; }
static void rec_load(rec_state *st)
{
    char b[128]; int fd, n; long a = 0, c = 0, k = 0, nr = 0, rf = 0, pu = 0;
    memset(st, 0, sizeof *st);
    fd = open(AAP_DSPREC, O_RDONLY);
    if (fd < 0) return;
    n = (int)read(fd, b, sizeof b - 1); close(fd);
    if (n <= 0) return;
    b[n] = 0;
    if (sscanf(b, "%ld %ld %ld %ld %ld %ld", &a, &c, &k, &nr, &rf, &pu) >= 3 && a >= 0 && c >= 0 && k >= 0 && k < 1000) {
        st->last = a; st->last_reboot = c; st->n = (int)k;
        if (nr >= 0 && nr < 1000 && rf >= 0 && pu >= 0) { st->nreb = (int)nr; st->reb_first = rf; st->paused_until = pu; }
    }
}
static void rec_save(const rec_state *st)
{
    char b[128]; int fd, n;
    fd = open(AAP_DSPREC, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    n = snprintf(b, sizeof b, "%ld %ld %d %d %ld %ld\n", st->last, st->last_reboot, st->n, st->nreb, st->reb_first, st->paused_until);
    if (n > 0) write(fd, b, (unsigned)n);
    close(fd);
}
/* sleep ms, but return early when cicaalive is asked to stop */
static void rec_wait(unsigned ms)
{
    while (ms && !stop_requested()) { unsigned s = ms > 100u ? 100u : ms; usleep(s * 1000u); ms -= s; }
}
static int live_session(ring_hdr *r, uint32_t vlead)
{
    for (;;) {
        int rc, kind, act; rec_state st; unsigned wait_ms;
        g_stalled = 0;
        rc = live_once(r, vlead);
        if (stop_requested()) return rc;
        if (rc == 3) continue;           /* v4.6.8: planned, not a stall: no backoff, no reboot */
        if ((kind = g_stalled) == 0) {
            if (!d.fatal) return rc;
            kind = 4;
        }
        rec_load(&st);
        act = rec_decide(&st, mono_s(), kind >= 1 && kind <= 3, &wait_ms);   /* v4.6.1: 4 stream error, 5 feed stall: no reboot */
        rec_save(&st);
        g_paused_until = st.paused_until;
        if (act == REC_PAUSED)
            lg("V4.5 RECOVERY PAUSED: %d DSP reboots within %d s did not help (kind %d) -> no reboot for %d s, "
               "a DSP session keeps running (AA audio), retry at mono %ld or at the next cicaalive start",
               st.nreb, REC_PAUSE_WINDOW, kind, REC_PAUSE_S, st.paused_until);
        lg("DSP STALL kind %d (#%d of this series, reboot #%d) -> wait %u ms, then %s", kind, st.n, st.nreb, wait_ms,
           act == REC_REBOOT ? "DSP reboot + new session" : "new DSP session");
        rec_wait(wait_ms);
        if (stop_requested()) return rc;
        if (act == REC_REBOOT) dsp_reset();
    }
}

static int live(int secs_unused)
{
    ring_hdr *r; int rc = 1, f, order[4], n = 0, i; uint32_t vlead = AAP_VLEAD_MS * 1000u;
    (void)secs_unused;
    /* vlead_ms.txt: a number (50..2000 ms), or EXPERIMENTAL "nopts" / "pts-1";
     * optional 2nd word "dbg100" (diagnostic, logs ON only matters).
     * NOTE (car 2026-11-10): nopts -> frames skipped at output, pts-1 -> frames held
     * (prop 14 takes microseconds, DSP does /1000*45, so 0xffffffff is far future).
     * once the clock runs, video frames carry no PTS (or PTS -1). The DSP then takes
     * avSyncShowFrame's "Show Vid no pts" path (pts == -1 -> shown as soon as decoded,
     * never "late"/skipped): lowest latency, no A/V sync (AA does not need it). */
    { FILE *fp = fopen(AAP_VLEAD_TXT, "r"); char w[16]; unsigned v;
      if (fp) {
          if (fscanf(fp, "%15s", w) == 1) {
              char w2[16];
              if (!strcmp(w, "nopts")) g_vmode = 1;
              else if (!strcmp(w, "pts-1")) g_vmode = 2;
              else if (sscanf(w, "%u", &v) == 1 && v >= 50 && v <= 2000) vlead = v * 1000u;
              if (fscanf(fp, "%15s", w2) == 1 && !strcmp(w2, "dbg100")) g_dbglvl = 100;
          }
          fclose(fp);
      } }
    {   /* v4.5.2: dspdbg.txt "N" (1..100): DSP debug level N for the whole session + classified log
           (only with logs ON; without logs there is nobody to read it -> v4.5.1 behaviour) */
        FILE *fp = fopen(AAP_DSPDBG_TXT, "r"); unsigned v;
        if (fp) { if (g_log && fscanf(fp, "%u", &v) == 1 && v >= 1 && v <= 100) { g_dbglvl = v; g_dbg_keep = 1; } fclose(fp); }
    }
    { FILE *fp = fopen(AAP_IDR_TXT, "r"); unsigned v;
      if (fp) { if (fscanf(fp, "%u", &v) == 1 && (v == 0 || (v >= 3 && v <= 120))) g_idr_every = v * 1000000u; fclose(fp); } }
    {   /* v4: vfc.txt "K hold_ms guard_ms" (libcicaa reads K/hold); here only guard_ms, 0 = off */
        FILE *fp = fopen(AAP_VFC_TXT, "r"); char w[16]; unsigned k, hm, gm;
        if (fp) {
            if (fscanf(fp, "%15s", w) == 1 && sscanf(w, "%u", &k) == 1 && fscanf(fp, "%u %u", &hm, &gm) == 2 && (gm == 0 || (gm >= 300 && gm <= 20000)))
                g_guard_us = gm * 1000u;
            fclose(fp);
        } }
    {   /* v4.6.1: vtrim.txt "off" or margin in ms (20..1000), default 60 */
        FILE *fp = fopen(AAP_VTRIM_TXT, "r"); char w[16]; unsigned v;
        if (fp) {
            if (fscanf(fp, "%15s", w) == 1) {
                if ((w[0] == 'o' || w[0] == 'O') && (w[1] == 'f' || w[1] == 'F')) g_vt_on = 0;
                else if (sscanf(w, "%u", &v) == 1 && v >= 20 && v <= 1000) g_vt_margin = v * 1000u;
            }
            fclose(fp);
        } }
    {   /* v2: the E61 4.6.11 DSP image (patched copy, same size as the car's original) */
        struct stat sb;
        g_e61dsp = stat(AAP_DSP_IMG, &sb) == 0 && sb.st_size == 2026684;
    }
    lg("V461 vtrim %s margin %u ms, clock hold after %u ms (max %u s), feed-stall + 2.5 s stall detectors on",
       g_vt_on ? "ON" : "OFF (vtrim.txt)", (unsigned)(g_vt_margin / 1000u), VT_HOLD_US / 1000u, VT_HOLD_MAX_US / 1000000u);
    lg("dspdbg %s (DSP debug level %u%s)", g_dbg_keep ? "ON" : "off", g_dbglvl, g_dbg_keep ? " kept all session, DSPT/DSPM lines" : ", lowered to 1 after 1 s as v4.5.1");
    lg("video lead %u ms dsp_dbg=%u mode=%s e61dsp=%d idr_refresh=%u s guard=%u ms (v4 flow control reporting on)",  (unsigned)(vlead / 1000), g_dbglvl, g_vmode == 1 ? "nopts" : g_vmode == 2 ? "pts-1" : "pts", g_e61dsp, (unsigned)(g_idr_every / 1000000u), (unsigned)(g_guard_us / 1000u));
    alat_load();                        /* v4.6.1 */
    {   char b[32]; int k = 0; FILE *fp = fopen(AAP_VSESS_TXT, "r");
        if (fp) { k = (int)fread(b, 1, sizeof b - 1, fp); fclose(fp); }
        b[k > 0 ? k : 0] = 0;
        if (fp && unlink(AAP_VSESS_TXT)) b[0] = 0;       /* a test setting counts for one run only */
        sl_parse(b, &g_sl);
        lg("V468 planned session change %s: at %u frames or %u s, in a silent moment from %u frames or %u s%s", g_sl.on ? "ON" : "OFF",
           SL_HARD_FR, (unsigned)g_sl.hard_s, SL_SOFT_FR, SL_SOFT_S, fp ? " (vsess.txt)" : "");
    }
    r = ring_open(); if (!r) { lg("ring open failed errno=%d", errno); return 1; }
    r->reader_pid = (uint32_t)getpid();
    {   /* v4.5.1: a new cicaalive run (AA start / display restart) retries reboots at once */
        rec_state st; rec_load(&st);
        if (st.paused_until || st.nreb) lg("V4.5 RECOVERY: new cicaalive run, reboot count %d%s reset", st.nreb, st.paused_until ? " and pause" : "");
        rec_new_run(&st); rec_save(&st); g_paused_until = 0;
    }
    g_ring = r;
    g_ar = aring_open();
    lg("RING attached size=%u cfg_len=%u frames_in=%u drop=%u %ux%u audio_ring=%s", (unsigned)r->size, (unsigned)r->cfg_len,
       (unsigned)r->frames_in, (unsigned)r->frames_drop, (unsigned)r->width, (unsigned)r->height, g_ar ? "ok" : "FAILED");
    (void)f; order[n++] = FMT_AAC;   /* phone AAC passthrough (silent AAC until the phone sends audio) */
    if (!g_ar) { n = 0; order[n++] = FMT_AAC; }
    for (i = 0; i < n && !stop_requested(); i++) {
        g_fmt = order[i];
        rc = live_session(r, vlead);
        if (rc == 1 && g_fmt == FMT_AAC) { int k; for (k = 0; k < 3 && rc == 1 && !stop_requested(); k++) { lg("AAC init retry %d", k + 1); sleep(1); rc = live_session(r, vlead); } }
        if (rc != 2) break;
        usleep(300000);
    }
    r->reader_pid = 0;
    return rc == 2 ? 1 : rc;
}

