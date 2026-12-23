/* v3.1 MIC1: "cicaalive mic [logfile]" - the car's microphone (FACBMIC) and speech
 * output (FABSDS) for Android Auto voice, in its own process. Started by libcicaa when
 * the phone opens the AA microphone; ends when libcicaa sets quit (or HmiMain is gone).
 * libasound.so.2 (boot IFS /lib) is loaded with dlopen here only: neither HmiMain nor the
 * video mode of cicaalive ever loads it.
 *
 * Parameters (proven statically on 4.6.11, see aa_mic.h / NOTES_B.md "v3.1"):
 *  capture  /dev/snd/FACBMIC (card 0 device 0), raw channel API exactly as the CIC's own
 *           mic test (CicHighEceUsaSecond): snd_pcm_open_name(..., 2 = capture),
 *           params {channel 1, mode 1 block, interleave, format 4 = S16_LE, 11025 Hz,
 *           4 voices, start 1, stop 1, fragment 8192, frags 1..1}, snd_pcm_channel_prepare(1),
 *           snd_pcm_read(8192). One voice (default 2, as the speech dialog) is DC-blocked,
 *           amplified (gain), resampled 11025 -> 16000 Hz and written to the mic ring.
 *  playback /dev/snd/FABSDS (card 0 device 1; mic-up1218 route=up: /dev/snd/FABNavi, device 0,
 *           same device line in etc/sss), plugin API exactly as the CIC's speech
 *           prompter (libpal_audio StarRec_PAL_AudioOut_Open_Device): snd_pcm_open(..., 1),
 *           plugin_set_disable(2), params {channel 0, mode 1, interleave, format 4,
 *           22050 Hz, 1 voice, special 0x201, start 2, stop 1, fragment 2048, frags 1..1},
 *           plugin_prepare(0), plugin_write. AA speech (16 kHz mono, /cicaa_audio ring 1)
 *           is resampled to 22050 Hz; 0.35 s prebuffer per phrase, drained at the end.
 * Struct offsets are those the BMW callers write (params 0x2f0 bytes, setup 0x2d8 bytes;
 * our buffers are larger and zeroed). */
#include <dlfcn.h>
#include "aa_mic.h"

typedef struct snd_pcm snd_pcm_t;
static struct {
    int (*open_name)(snd_pcm_t **, const char *, int);
    int (*open)(snd_pcm_t **, int, int, int);
    int (*close)(snd_pcm_t *);
    int (*ch_params)(snd_pcm_t *, void *);
    int (*ch_prepare)(snd_pcm_t *, int);
    int (*ch_setup)(snd_pcm_t *, void *);
    int (*read)(snd_pcm_t *, void *, size_t);
    int (*pl_disable)(snd_pcm_t *, unsigned);
    int (*pl_params)(snd_pcm_t *, void *);
    int (*pl_prepare)(snd_pcm_t *, int);
    int (*pl_write)(snd_pcm_t *, const void *, size_t);
    int (*pl_drain)(snd_pcm_t *);
    const char *(*err)(int);
} A;
static mic_hdr *g_mh;
static volatile int g_mstop;

/* params / setup field offsets (snd_pcm_channel_params_t / _setup_t of this libasound) */
enum { P_CHANNEL = 0, P_MODE = 4, P_INTERLEAVE = 24, P_FORMAT = 28, P_RATE = 32, P_VOICES = 36,
       P_SPECIAL = 40, P_START = 0x1d8, P_STOP = 0x1dc, P_FRAG = 0x1e8, P_FMIN = 0x1ec, P_FMAX = 0x1f0,
       S_FORMAT = 12, S_RATE = 16, S_VOICES = 20, S_FRAG = 0x1c8, S_MIXGID = 0x268 };
static void put32(unsigned char *p, int off, uint32_t v) { memcpy(p + off, &v, 4); }
static uint32_t get32(const unsigned char *p, int off) { uint32_t v; memcpy(&v, p + off, 4); return v; }
static const char *serr(int rc) { return A.err ? A.err(rc) : "?"; }

static int asound_load(void)
{
    void *h = dlopen("libasound.so.2", RTLD_NOW);
    if (!h) h = dlopen("/lib/libasound.so.2", RTLD_NOW);
    if (!h) { lg("MIC dlopen libasound.so.2 failed"); return -1; }
#define SYM(f, n) *(void **)&A.f = dlsym(h, n)
    SYM(open_name, "snd_pcm_open_name"); SYM(open, "snd_pcm_open"); SYM(close, "snd_pcm_close");
    SYM(ch_params, "snd_pcm_channel_params"); SYM(ch_prepare, "snd_pcm_channel_prepare");
    SYM(ch_setup, "snd_pcm_channel_setup"); SYM(read, "snd_pcm_read");
    SYM(pl_disable, "snd_pcm_plugin_set_disable"); SYM(pl_params, "snd_pcm_plugin_params");
    SYM(pl_prepare, "snd_pcm_plugin_prepare"); SYM(pl_write, "snd_pcm_plugin_write");
    SYM(pl_drain, "snd_pcm_plugin_playback_drain"); SYM(err, "snd_strerror");
#undef SYM
    if (!(A.open_name && A.open && A.close && A.ch_params && A.ch_prepare && A.ch_setup && A.read &&
          A.pl_disable && A.pl_params && A.pl_prepare && A.pl_write && A.pl_drain)) {
        lg("MIC libasound: symbol missing"); return -1;
    }
    return 0;
}
static void setup_log(snd_pcm_t *pcm, int channel, const char *tag)
{
    static unsigned char s[1024], gid[1024];
    int rc;
    memset(s, 0, sizeof s); memset(gid, 0, sizeof gid);
    put32(s, 0, (uint32_t)channel);
    put32(s, S_MIXGID, (uint32_t)(unsigned long)gid);      /* as the CIC's callers do */
    rc = A.ch_setup(pcm, s);
    if (rc < 0) { lg("MIC %s setup rc=%d %s", tag, rc, serr(rc)); return; }
    lg("MIC %s setup: format=%u rate=%u voices=%u frag=%u", tag, (unsigned)get32(s, S_FORMAT),
       (unsigned)get32(s, S_RATE), (unsigned)get32(s, S_VOICES), (unsigned)get32(s, S_FRAG));
}

/* ---------------- capture: FACBMIC 11025 Hz x 4 -> one voice 16 kHz ---------------- */
#define CAP_RATE 11025
#define CAP_VOICES 4
#define CAP_FRAG 8192
static snd_pcm_t *cap_open(void)
{
    static unsigned char p[1024];
    snd_pcm_t *pcm = 0; int rc, how = 0;
    rc = A.open_name(&pcm, "/dev/snd/FACBMIC", 2);
    if (rc < 0 || !pcm) { lg("MIC open /dev/snd/FACBMIC rc=%d %s -> card 0 device 0", rc, serr(rc)); pcm = 0; how = 1; rc = A.open(&pcm, 0, 0, 2); }
    if (rc < 0 || !pcm) { lg("MIC capture open rc=%d %s (busy = BMW voice control has it?)", rc, serr(rc)); g_mh->cap_err = rc; return 0; }
    memset(p, 0, sizeof p);
    put32(p, P_CHANNEL, 1); put32(p, P_MODE, 1);
    put32(p, P_INTERLEAVE, 1); put32(p, P_FORMAT, 4); put32(p, P_RATE, CAP_RATE); put32(p, P_VOICES, CAP_VOICES);
    put32(p, P_START, 1); put32(p, P_STOP, 1); put32(p, P_FRAG, CAP_FRAG); put32(p, P_FMIN, 1); put32(p, P_FMAX, 1);
    rc = A.ch_params(pcm, p);
    if (rc < 0) { lg("MIC capture params rc=%d %s", rc, serr(rc)); g_mh->cap_err = rc; A.close(pcm); return 0; }
    rc = A.ch_prepare(pcm, 1);
    if (rc < 0) { lg("MIC capture prepare rc=%d %s", rc, serr(rc)); g_mh->cap_err = rc; A.close(pcm); return 0; }
    setup_log(pcm, 1, "capture");
    lg("MIC capture open (%s): 11025 Hz x 4, voice %u, gain %u", how ? "card 0 device 0" : "/dev/snd/FACBMIC",
       (unsigned)g_mh->voice, (unsigned)g_mh->gain);
    return pcm;
}
static uint32_t isqrt64(uint64_t v) { uint64_t r = 0, b = 1ull << 62; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return (uint32_t)r; }
static struct { int32_t last, hp_x, hp_y; uint32_t pos; uint64_t sq[4]; uint32_t n, pk[4], secs; uint64_t t_open; } g_cs;
/* v4.6.2 dump (mic.txt "dump", logs on): the first 30 s of what the phone gets (16 kHz mono
 * S16LE, all captures of this helper back to back) kept in RAM, written at capture close to
 * logs/mic16k.raw (the HDD is never touched from the capture loop: 1 fragment of slack only) */
#define DUMP_MAX (30u * 32000u)
static uint8_t *g_dump; static uint32_t g_dumpn; static int g_dump_written;
static void dump_add(const uint8_t *d, uint32_t from, uint32_t to)
{
    if (!g_mh->dump || !g_log) return;
    if (!g_dump) { g_dump = (uint8_t *)malloc(DUMP_MAX); if (!g_dump) { g_mh->dump = 0; lg("MIC dump: no memory"); return; } }
    while (from != to && g_dumpn < DUMP_MAX) { g_dump[g_dumpn++] = d[from & (MIC_RING - 1)]; from++; }
}
static void dump_write(void)
{
    FILE *f;
    if (!g_dump || !g_dumpn || g_dump_written == (int)g_dumpn) return;
    f = fopen(AAP_LOGDIR "/mic16k.raw", "wb");
    if (!f) { lg("MIC dump: cannot write " AAP_LOGDIR "/mic16k.raw"); return; }
    fwrite(g_dump, 1, g_dumpn, f); fclose(f); g_dump_written = (int)g_dumpn;
    lg("MIC dump: %u bytes = %u ms of 16 kHz mono S16LE -> " AAP_LOGDIR "/mic16k.raw", (unsigned)g_dumpn, (unsigned)(g_dumpn / 32u));
}
static void cap_process(const int16_t *in, unsigned frames)
{
    static int32_t s[1 + CAP_FRAG / 8];
    const uint32_t step = (uint32_t)(((uint64_t)CAP_RATE << 16) / 16000u);   /* 0.689 in Q16 */
    unsigned v = g_mh->voice < 4 ? g_mh->voice : 2, i, k;
    int32_t gain = (int32_t)(g_mh->gain >= 1 && g_mh->gain <= 16 ? g_mh->gain : 1);
    uint8_t *d = mic_data(g_mh); uint32_t w = g_mh->wpos;
    if (frames > CAP_FRAG / 8) frames = CAP_FRAG / 8;
    for (i = 0; i < frames; i++) {
        int32_t x, y;
        int nz = 0;
        for (k = 0; k < 4; k++) {
            int32_t t = in[i * 4 + k], m = t < 0 ? -t : t;
            g_cs.sq[k] += (uint64_t)((int64_t)t * t);
            if ((uint32_t)m > g_cs.pk[k]) g_cs.pk[k] = (uint32_t)m;
            nz |= t != 0;
        }
        if (nz) g_mh->nonzero++;
        x = in[i * 4 + v];
        y = x - g_cs.hp_x + ((g_cs.hp_y * 32604) >> 15);     /* DC blocker, pole 0.995 */
        g_cs.hp_x = x; g_cs.hp_y = y;
        y *= gain;
        s[i + 1] = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
    }
    g_cs.n += frames;
    if (g_cs.n >= CAP_RATE) {                               /* ~1 s: per-voice RMS for the log */
        for (k = 0; k < 4; k++) { g_mh->rms[k] = isqrt64(g_cs.sq[k] / g_cs.n); g_mh->peak[k] = g_cs.pk[k]; g_cs.sq[k] = 0; g_cs.pk[k] = 0; }
        g_cs.n = 0;
        /* v4.6.2: level of every voice, each second for the first 30 s of a capture, then every 10 s.
           All zero = no speech audio connection (FACBMIC is silent without 0x31, car logs v3.1/v4.2). */
        g_cs.secs++;
        if (g_cs.secs <= 30 || !(g_cs.secs % 10))
            lg("MIC level %us: rms v0..3 %u %u %u %u | peak %u %u %u %u | nonzero frames %u | voice %u x gain %u",
               (unsigned)g_cs.secs, (unsigned)g_mh->rms[0], (unsigned)g_mh->rms[1], (unsigned)g_mh->rms[2], (unsigned)g_mh->rms[3],
               (unsigned)g_mh->peak[0], (unsigned)g_mh->peak[1], (unsigned)g_mh->peak[2], (unsigned)g_mh->peak[3],
               (unsigned)g_mh->nonzero, (unsigned)g_mh->voice, (unsigned)g_mh->gain);
    }
    s[0] = g_cs.last;
    while ((g_cs.pos >> 16) < frames) {                     /* linear interpolation s[j]..s[j+1] */
        uint32_t j = g_cs.pos >> 16, f = g_cs.pos & 0xffff;
        int32_t o = s[j] + (int32_t)(((int64_t)(s[j + 1] - s[j]) * (int32_t)f) >> 16);
        d[w & (MIC_RING - 1)] = (uint8_t)o; d[(w + 1) & (MIC_RING - 1)] = (uint8_t)(o >> 8);
        w += 2; g_cs.pos += step;
    }
    g_cs.pos -= frames << 16;
    g_cs.last = s[frames];
    dump_add(d, g_mh->wpos, w);
    __asm__ __volatile__("" ::: "memory");
    g_mh->wpos = w;
}
static void *cap_thread(void *u)
{
    static int16_t buf[CAP_FRAG / 2];
    snd_pcm_t *pcm = 0; int bad = 0; (void)u;
    while (!g_mstop) {
        if (!g_mh->want_cap) {
            if (pcm) { A.close(pcm); pcm = 0; lg("MIC capture closed (reads=%u errors=%u nonzero frames=%u)", (unsigned)g_mh->cap_reads, (unsigned)g_mh->cap_errs, (unsigned)g_mh->nonzero); dump_write(); }
            if (g_mh->cap_state != MIC_IDLE) g_mh->cap_state = MIC_IDLE;
            usleep(10000); continue;
        }
        if (!pcm) {
            if (g_mh->cap_state == MIC_FAILED) { usleep(10000); continue; }    /* until want_cap drops */
            g_mh->cap_state = MIC_OPENING;
            memset(&g_cs, 0, sizeof g_cs); bad = 0; g_mh->nonzero = 0;
            pcm = cap_open();
            g_mh->cap_state = pcm ? MIC_RUNNING : MIC_FAILED;
            continue;
        }
        {
            int r = A.read(pcm, buf, CAP_FRAG);
            if (r <= 0 || (r % (CAP_VOICES * 2))) {
                g_mh->cap_errs++; g_mh->cap_err = r;
                if (g_mh->cap_errs < 5 || !(g_mh->cap_errs & 63)) lg("MIC capture read rc=%d %s -> prepare", r, r < 0 ? serr(r) : "");
                A.ch_prepare(pcm, 1);
                if (++bad > 50) { lg("MIC capture keeps failing -> closed"); A.close(pcm); pcm = 0; g_mh->cap_state = MIC_FAILED; }
                usleep(5000); continue;
            }
            bad = 0; g_mh->cap_reads++;
            cap_process(buf, (unsigned)r / (CAP_VOICES * 2));
        }
    }
    if (pcm) { A.close(pcm); lg("MIC capture closed at exit (reads=%u nonzero frames=%u)", (unsigned)g_mh->cap_reads, (unsigned)g_mh->nonzero); }
    dump_write();
    g_mh->cap_state = MIC_IDLE;
    return 0;
}

/* ---------------- playback: AA speech (ch5) 16 kHz -> FABSDS 22050 Hz ---------------- */
#define PB_RATE 22050
#define PB_FRAG 2048                       /* bytes = 1024 mono samples, as the CIC prompter */
static snd_pcm_t *pb_open(void)
{
    static unsigned char p[1024];
    snd_pcm_t *pcm = 0; int rc, how = 0;
    /* mic-up1218 (upstream dbd16ec/44614cd): FABNavi = playback device 0, the CIC's navigation
       prompter; etc/sss/<lang>/default.cfg gives it the same device line as FABSDS
       (PAL,1,FRAME,1024,22050,...), so the same params below. libcicaa only sets want_play
       while the plugin holds connection 0x58 (eSRC_NAV_AUTO -> speakers). */
    int navi = g_mh->pb_navi != 0;
    const char *dev = navi ? "/dev/snd/FABNavi" : "/dev/snd/FABSDS";
    rc = A.open_name(&pcm, dev, 1);
    if (rc < 0 || !pcm) { lg("MIC open %s rc=%d %s -> card 0 device %d", dev, rc, serr(rc), navi ? 0 : 1); pcm = 0; how = 1; rc = A.open(&pcm, 0, navi ? 0 : 1, 1); }
    if (rc < 0 || !pcm) { lg("MIC playback open rc=%d %s", rc, serr(rc)); g_mh->play_err = rc; return 0; }
    A.pl_disable(pcm, 2);
    memset(p, 0, sizeof p);
    put32(p, P_CHANNEL, 0); put32(p, P_MODE, 1);
    put32(p, P_INTERLEAVE, 1); put32(p, P_FORMAT, 4); put32(p, P_RATE, PB_RATE); put32(p, P_VOICES, 1);
    put32(p, P_SPECIAL, 0x201);
    put32(p, P_START, 2); put32(p, P_STOP, 1); put32(p, P_FRAG, PB_FRAG); put32(p, P_FMIN, 1); put32(p, P_FMAX, 1);
    rc = A.pl_params(pcm, p);
    if (rc < 0) { lg("MIC playback params rc=%d %s", rc, serr(rc)); g_mh->play_err = rc; A.close(pcm); return 0; }
    rc = A.pl_prepare(pcm, 0);
    if (rc < 0) { lg("MIC playback prepare rc=%d %s", rc, serr(rc)); g_mh->play_err = rc; A.close(pcm); return 0; }
    lg("MIC playback open (%s%s): 22050 Hz mono", how ? "card 0 device " : dev, how ? (navi ? "0" : "1") : "");
    return pcm;
}
static void *pb_thread(void *u)
{
    static int16_t out[PB_FRAG / 2];
    const uint32_t step = (uint32_t)((16000ull << 16) / PB_RATE);   /* 0.7256 in Q16 */
    aring_hdr *ar = g_ar; snd_pcm_t *pcm = 0;
    uint32_t rpos = ar ? ar->wpos[1] : 0, pos = 0, o = 0;
    int32_t prev = 0; uint64_t last_data = 0, retry = 0, wchg = 0; int errs = 0;
    uint32_t lastw = rpos;
    (void)u;
    while (!g_mstop) {
        uint32_t avail = ar ? ar->wpos[1] - rpos : 0;
        uint8_t *d = ar ? aring_data(ar, 1) : 0;
        if (avail > ARING_CH - 8192u) { rpos = ar->wpos[1] - 16000u; avail = 16000u; }   /* far behind: newest 0.5 s */
        if (ar && ar->wpos[1] != lastw) { lastw = ar->wpos[1]; wchg = now_us(); }
        if (!pcm) {
            if (!g_mh->want_play) {
                /* mic-up1218 route=up (pb_navi 1): a prompt waits in the ring until the plugin holds 0x58
                   (upstream 44614cd: FABNavi never before 0x58); dropped when stale (1.5 s quiet, > 2 s queued)
                   or while the mic connection is up (pb_navi 2: the phone's listening beep, as upstream) */
                if (ar && !(g_mh->pb_navi == 1 && avail < 64000u && now_us() - wchg < 1500000u)) rpos = ar->wpos[1];
                usleep(10000); continue;
            }
            /* 0.35 s prebuffer; mic-up1218 route=up: a shorter phrase (ring quiet 0.3 s) plays too */
            if ((avail < 11200u && !(g_mh->pb_navi && avail >= 2u && now_us() - wchg > 300000u)) || now_us() < retry) { usleep(10000); continue; }
            g_mh->play_state = MIC_RUNNING;      /* review 2nd pass: busy already while opening (plugin keeps 0x58) */
            pcm = pb_open();
            g_mh->play_state = pcm ? MIC_RUNNING : MIC_FAILED;
            if (!pcm) { rpos = ar->wpos[1]; retry = now_us() + 3000000u; continue; }          /* no answer audio; retry later */
            o = 0; pos = 0; prev = 0; errs = 0; last_data = now_us();
            continue;
        }
        /* mic-up1218: FABNavi stops as soon as the plugin closes the 0x58 gate (it releases 0x58 one
           tick later), even in the middle of a phrase; the rest of it is dropped */
        if (g_mh->pb_navi && !g_mh->want_play) {
            A.pl_drain(pcm); A.close(pcm); pcm = 0; g_mh->play_state = MIC_IDLE; o = 0; rpos = ar->wpos[1];
            lg("MIC playback: 0x58 gate closed -> FABNavi closed (frags=%u errors=%u)", (unsigned)g_mh->play_frags, (unsigned)g_mh->play_errs);
            continue;
        }
        /* fill one fragment (1024 samples @ 22050 Hz from ~743 samples @ 16 kHz) */
        if (avail >= 2u) last_data = now_us();
        while (o < PB_FRAG / 2) {
            int32_t cur, s;
            while ((pos >> 16) >= 1) {                     /* need the next input sample */
                if (ar->wpos[1] - rpos < 2u) break;
                prev = (int16_t)(d[rpos & (ARING_CH - 1)] | (d[(rpos + 1) & (ARING_CH - 1)] << 8));
                rpos += 2; pos -= 1u << 16;
            }
            if ((pos >> 16) >= 1 || ar->wpos[1] - rpos < 2u) break;    /* out of data */
            cur = (int16_t)(d[rpos & (ARING_CH - 1)] | (d[(rpos + 1) & (ARING_CH - 1)] << 8));
            s = prev + (int32_t)(((int64_t)(cur - prev) * (int32_t)(pos & 0xffff)) >> 16);
            out[o++] = (int16_t)s; pos += step;
        }
        if (o < PB_FRAG / 2) {
            uint64_t idle = now_us() - last_data;
            if (!g_mh->want_play || idle > 300000u) {        /* phrase over (or route gone): pad, drain, close */
                if (o) { memset(out + o, 0, (PB_FRAG / 2 - o) * 2); A.pl_write(pcm, out, PB_FRAG); g_mh->play_frags++; o = 0; }
                A.pl_drain(pcm); A.close(pcm); pcm = 0; g_mh->play_state = MIC_IDLE;
                lg("MIC playback phrase done, closed (frags=%u errors=%u)", (unsigned)g_mh->play_frags, (unsigned)g_mh->play_errs);
                continue;
            }
            if (idle > 40000u) {                             /* short gap: pad with silence, keep the device fed */
                memset(out + o, 0, (PB_FRAG / 2 - o) * 2); o = PB_FRAG / 2;
            } else { usleep(5000); continue; }
        }
        {
            int w = A.pl_write(pcm, out, PB_FRAG);
            o = 0;
            if (w < PB_FRAG) {
                g_mh->play_errs++; g_mh->play_err = w;
                if (g_mh->play_errs < 5) lg("MIC playback write %d %s -> prepare", w, w < 0 ? serr(w) : "");
                A.pl_prepare(pcm, 0);
                if (++errs > 30) { lg("MIC playback keeps failing -> closed"); A.close(pcm); pcm = 0; g_mh->play_state = MIC_FAILED; }
            } else { errs = 0; g_mh->play_frags++; }
        }
    }
    if (pcm) { A.pl_drain(pcm); A.close(pcm); }
    g_mh->play_state = MIC_IDLE;
    return 0;
}

static int mic_main(void)
{
    int fd; void *m; pthread_t ct, pt; int i, have_pb = 0;
    fd = shm_open(MIC_NAME, O_RDWR, 0666);
    if (fd < 0) { lg("MIC no %s", MIC_NAME); return 2; }
    m = mmap(0, MIC_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (m == MAP_FAILED) { lg("MIC mmap failed"); return 2; }
    g_mh = (mic_hdr *)m;
    if (g_mh->magic != MIC_MAGIC || g_mh->ring != MIC_RING) { lg("MIC bad shm header"); return 2; }
    g_mh->helper_pid = (uint32_t)getpid();
    if (asound_load()) { g_mh->cap_state = MIC_FAILED; return 3; }
    g_ar = aring_open();
    if (pthread_create(&ct, 0, cap_thread, 0)) { lg("MIC capture thread failed"); g_mh->cap_state = MIC_FAILED; return 4; }
    if (g_ar && pthread_create(&pt, 0, pb_thread, 0) == 0) have_pb = 1;
    lg("MIC helper running (speech ring %s)", g_ar ? "ok" : "missing: no answer playback");
    while (!g_mh->quit && getppid() != 1) { g_mh->beat++; usleep(20000); }
    lg("MIC helper exit (%s)", g_mh->quit ? "quit" : "parent gone");
    g_mstop = 1;
    for (i = 0; i < 50 && (g_mh->cap_state != MIC_IDLE || (have_pb && g_mh->play_state == MIC_RUNNING)); i++) usleep(20000);
    return 0;      /* process exit closes whatever a stuck thread still holds */
}
