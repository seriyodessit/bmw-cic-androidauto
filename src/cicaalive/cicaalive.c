/* cicaalive: live Android Auto H.264 + AAC -> TI DM642 DSP, own dspipc writer.
 *
 * Started by the AAPlugin plugin once the video/audio path is routed (source 8 ->
 * sink 1, layer 26). Usage: cicaalive live [logfile]. Without logfile nothing is
 * written. Stops when /dev/shmem/aap.stop exists or the parent (HmiMain) exits.
 * v3.1: "cicaalive mic [logfile]" is the microphone helper (mic.inc), started by libcicaa.
 *
 * Protocol = BMW writer_dm642.so: dspipc_create dm642.0, alloc 0x840c shm, command
 * channels 0x15/0x14, stream channel 0x20, 0x8400-byte 'MPEG' packets of MRAE
 * entries, one in flight, buffer-return ack. Input = shm rings /cicaa_live
 * (avcC + length-prefixed frames) and /cicaa_audio (phone AAC), filled by libcicaa. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "aa_ring.h"
#include "aap_paths.h"
#include "aac_sil.h"

/* libdspipc.so (car /lib/libdspipc.so), prototypes from decompile */
/* v48e: real call site libdspipc 0x3388..0x339a: cb(r4=channel, r5=size, r6=data, r7=user);
 * buffer-return 0x3438..0x3446: cb(r4=channel, r5=x, r6=user). (Ghidra had dropped r4.) */
typedef int (*cmd_cb)(void *ch, unsigned size, const unsigned char *data, void *user);
typedef int (*buf_cb)(void *ch, unsigned x, void *user);
typedef struct { int fd; unsigned char *ptr; int id; } dsp_mem;
int dspipc_create(const char *path, void **h);
int dspipc_destroy(void **h);
int dspipc_alloc(void *h, unsigned size, dsp_mem *m);
int dspipc_free(void *h, dsp_mem *m);
int dspipc_opencommandchannel_prio(void *h, int chan, cmd_cb cb, void *user, void **ch, int prio);
int dspipc_openstreamchannel_prio(void *h, int chan, cmd_cb msg, buf_cb buf, void *user, void **ch, int prio);
int dspipc_closechannel(void *ch);
int dspipc_sendmessage(void *ch, unsigned size, void *msg);
int dspipc_senddata(void *ch, void *desc);
int dspipc_drain(void *ch);

#define PKT 0x8400
#define DATA_MAX 0x7ff8
#define ENT_MAX 123

static FILE *g_log; static struct timespec g_t0;
static unsigned g_dbglvl = 10;      /* DSP debug level at session start (vlead_ms.txt "dbg100" -> 100) */
static int g_dbg_keep;              /* v4.5.2: dspdbg.txt "N" -> level N for the whole session + classified DSP text log */
/* v2: buffered log. lg() only formats into RAM (mutex held for a memcpy); the logger
 * thread writes the buffer every AAP_LOG_FLUSH_MS with one write(). Car finding (v1, logs
 * ON): fprintf+fflush to the HDD per line from the DSP feeder thread went together with a
 * growing video backlog and no picture; with logs OFF the same build showed the picture.
 * At most AAP_LOG_MAX_PER_S lines per second, the rest is counted ("log lines dropped"). */
#define LBUF 65536
static char g_lbuf[LBUF]; static unsigned g_llen, g_ldrop, g_lsec, g_lcnt;
static pthread_mutex_t g_lmu = PTHREAD_MUTEX_INITIALIZER;
static void lg(const char *f, ...)
{
    struct timespec t; va_list a; double s; char line[400]; int n, k;
    if (!g_log) return;
    clock_gettime(CLOCK_MONOTONIC, &t);
    s = (t.tv_sec - g_t0.tv_sec) + (t.tv_nsec - g_t0.tv_nsec) / 1e9;
    n = snprintf(line, sizeof line, "%9.3f ", s);
    va_start(a, f); k = vsnprintf(line + n, sizeof line - n - 1, f, a); va_end(a);
    if (k < 0) k = 0;
    n += k; if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    pthread_mutex_lock(&g_lmu);
    if ((unsigned)t.tv_sec != g_lsec) { g_lsec = (unsigned)t.tv_sec; g_lcnt = 0; }
    if (++g_lcnt > AAP_LOG_MAX_PER_S || g_llen + (unsigned)n > LBUF) g_ldrop++;
    else { memcpy(g_lbuf + g_llen, line, (size_t)n); g_llen += (unsigned)n; }
    pthread_mutex_unlock(&g_lmu);
}
/* logger thread / exit only: swap out the buffer, write outside the lock */
static void lg_flush(void)
{
    static char out[LBUF]; unsigned n, drop; char tail[64];
    if (!g_log) return;
    pthread_mutex_lock(&g_lmu);
    n = g_llen; memcpy(out, g_lbuf, n); g_llen = 0; drop = g_ldrop; g_ldrop = 0;
    pthread_mutex_unlock(&g_lmu);
    if (n) write(fileno(g_log), out, n);
    if (drop) { int k = snprintf(tail, sizeof tail, "(log lines dropped: %u)\n", drop); write(fileno(g_log), tail, (unsigned)k); }
}
static int stop_requested(void) { return access(AAP_STOP, F_OK) == 0; }
#include "aa_ring.h"
static uint64_t now_us(void)
{ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec*1000000u + t.tv_nsec/1000u; }

/* ---------------- DSP side ---------------- */
static struct {
    void *h, *dbg, *cmd, *strm; dsp_mem mem; int have_mem;
    pthread_mutex_t mu; pthread_cond_t cv;
    volatile int buf_back, started, stopped, errors, fatal;
    uint32_t mra;
} d = { 0, 0, 0, 0, {-1, 0, 0}, 0, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER };

/* v48d: DSP callbacks run on libdspipc's own threads (small stack, unknown size
 * semantics; writer_dm642 clamps size to 0xfe). Callback = copy <=256 bytes to a
 * queue + state flags only. No stdio here. Logger thread formats later. */
#define MQ_N 64
#define MQ_SZ 256
static struct { unsigned n, size; unsigned char b[MQ_SZ]; } mq[MQ_N];
static volatile unsigned mq_w, mq_r, mq_lost, strm_msgs;
static pthread_mutex_t mqmu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_quit, g_resync;
static int g_t1_dump;               /* v4.6.1: raw type-1 messages logged in this DSP session (logger thread) */
static volatile int g_stalled;   /* v4.1: DSP stopped taking or showing frames in this session */
/* ---------------- v4: which frames the DSP has shown (flow control) ----------------
 * v3.1 car log: the phone sends ~26-30 fps, the DSP shows fewer (measured delay grew
 * 0.1-0.26 s per second in every session, up to 16 s; it shrank only while the phone sent
 * < ~20 fps), and since the late-frame skip is patched out (dspload) every frame is shown,
 * so the queue in the DSP's 1 MiB ES buffer grew without limit = the 5-10 s iDrive lag.
 * Now every frame sent to the DSP is remembered {seq, PTS ms, send time}; the DSP time
 * message (0xe7 type 1, displayed PTS at offset 20 in 45 kHz) retires every frame with a
 * PTS <= the displayed one and publishes the highest retired seq in the ring (fc_done).
 * libcicaa holds the phone's video ACK until the DSP is at most K frames behind, so the
 * phone can never run ahead of the DSP (it renders at the rate the DSP really shows).
 * Runs in the dspipc callback (no stdio, tiny critical section). */
#define FQ_N 256
static struct { uint32_t seq, pts_ms; uint32_t sent_us; } g_fq[FQ_N];
static unsigned g_fq_r, g_fq_w;
static pthread_mutex_t g_fqmu = PTHREAD_MUTEX_INITIALIZER;
static ring_hdr *g_ring;                  /* set in live() */
static volatile uint32_t g_shown_last_us, g_shown_n, g_shown_sec_us, g_shown_ms_last;
static volatile unsigned long g_shown_total;
/* v4.6.1: send->shown latency of the last retired frame (us), and "a DSP time message (0xe7 type 1)
   arrived in this DSP session" (= the DSP clock runs; ends the start-up clock hold, live.inc) */
static volatile uint32_t g_lat_last_us, g_lat_sum_ms, g_lat_n;
static volatile int g_t1_seen;
static uint64_t now_us(void);
static void fq_publish_locked(void)
{
    if (g_ring) g_ring->fc_dspq = g_fq_w - g_fq_r;
}
static void fq_push(uint32_t seq, uint32_t pts_ms)
{
    pthread_mutex_lock(&g_fqmu);
    if (g_fq_w - g_fq_r >= FQ_N) { if (g_ring) g_ring->fc_done = g_fq[g_fq_r % FQ_N].seq; g_fq_r++; }
    g_fq[g_fq_w % FQ_N].seq = seq; g_fq[g_fq_w % FQ_N].pts_ms = pts_ms; g_fq[g_fq_w % FQ_N].sent_us = (uint32_t)now_us();
    g_fq_w++; fq_publish_locked();
    pthread_mutex_unlock(&g_fqmu);
}
/* everything up to seq needs no more waiting (skipped / discarded frames) */
static void fq_done_all(uint32_t seq)
{
    pthread_mutex_lock(&g_fqmu);
    g_fq_r = g_fq_w; if (g_ring) { g_ring->fc_done = seq; fq_publish_locked(); }
    pthread_mutex_unlock(&g_fqmu);
}
/* age (us) of the oldest frame the DSP has not shown yet, 0 = none */
static uint32_t fq_oldest_age(void)
{
    uint32_t a = 0;
    pthread_mutex_lock(&g_fqmu);
    if (g_fq_w != g_fq_r) a = (uint32_t)now_us() - g_fq[g_fq_r % FQ_N].sent_us;
    pthread_mutex_unlock(&g_fqmu);
    return a;
}
static void fq_shown(uint32_t shown45)
{
    uint32_t ms = shown45 / 45u, now = (uint32_t)now_us();
    if (ms == g_shown_ms_last) return;
    g_shown_ms_last = ms; g_shown_last_us = now; g_shown_total++;
    if (now - g_shown_sec_us >= 1000000u) {
        if (g_ring) g_ring->fc_shown_fps10 = (uint32_t)((uint64_t)g_shown_n * 10000000u / (now - g_shown_sec_us ? now - g_shown_sec_us : 1));
        g_shown_sec_us = now; g_shown_n = 0;
    }
    g_shown_n++;
    if (g_ring) g_ring->fc_alive++;
    pthread_mutex_lock(&g_fqmu);
    while (g_fq_r != g_fq_w && (int32_t)(g_fq[g_fq_r % FQ_N].pts_ms - ms) <= 1) {
        if (g_ring) g_ring->fc_done = g_fq[g_fq_r % FQ_N].seq;
        if ((int32_t)(g_fq[g_fq_r % FQ_N].pts_ms - ms) >= -1) {      /* v4.6.1: the frame now on screen */
            uint32_t l = now - g_fq[g_fq_r % FQ_N].sent_us;
            if (l < 30000000u) { g_lat_last_us = l; g_lat_sum_ms += l / 1000u; g_lat_n++; }
        }
        g_fq_r++;
    }
    fq_publish_locked();
    pthread_mutex_unlock(&g_fqmu);
}
static int on_cmd(void *ch, unsigned size, const unsigned char *m, void *user)
{
    (void)ch;
    unsigned n = size > MQ_SZ ? MQ_SZ : size; uint32_t type = 0, code = 0;
    (void)user;
    if (!m) return -1;
    if (n >= 0x14) { memcpy(&type, m + 0x0c, 4); memcpy(&code, m + 0x10, 4); }
    pthread_mutex_lock(&mqmu);
    if (mq_w - mq_r < MQ_N) { unsigned i = mq_w % MQ_N; mq[i].n = n; mq[i].size = size; memcpy(mq[i].b, m, n); mq_w++; }
    else mq_lost++;
    pthread_mutex_unlock(&mqmu);
    if (n >= 24 && m[6] == 0xe7 && type == 1) { uint32_t s45; memcpy(&s45, m + 20, 4); g_t1_seen = 1; if (s45) fq_shown(s45); }
    if (n > 6 && m[6] == 0xe7) {
        pthread_mutex_lock(&d.mu);
        if (type == 4) d.started = 1;
        if (type == 5) d.stopped = 1;
        /* Every AVP_EVENT_ERROR ends the DSP session; live_session() then opens a new
           one. Car finding: after a non-fatal stream error the old "resync" (header +
           wait for IDR) often left the picture frozen until AA was reconnected, while a
           fresh DSP session recovers in about a second (one short flicker). */
        if (type == 3) { d.errors++; d.fatal = 1; (void)code; }
        pthread_cond_broadcast(&d.cv);
        pthread_mutex_unlock(&d.mu);
    }
    return 0;
}
static int on_strm(void *ch, unsigned size, const unsigned char *m, void *u) { (void)ch; (void)size; (void)m; (void)u; strm_msgs++; return 0; }
static int on_buf(void *ch, unsigned x, void *u)
{ (void)ch; (void)x; (void)u; pthread_mutex_lock(&d.mu); d.buf_back = 1; pthread_cond_broadcast(&d.cv); pthread_mutex_unlock(&d.mu); return 0; }
/* v48f: DSP starts its A/V clock only when the video ES pipe is full (no audio
 * stream) -> ~30 s with tiny AA P-frames. We prefill with H.264 filler NALs
 * (type 12, ignored by decoders) and, once "StartRefClk" is seen, give frames
 * PTS = arrival - clock_start + 150 ms so they show right after arrival. */
static volatile int g_clk, g_afull;
static volatile uint64_t g_clk_us;
/* ---------------- display delay control (logger thread) ----------------
 * Car finding: the DSP shows frames strictly in its own clock and the phone delivers
 * slightly faster, so the queue between arrival and display grows (~+1 ms per second,
 * from ~190 ms after a fresh start up to >1 s while scrolling). Shifting timestamps
 * does not help (tested). What helps is to let the DSP play out what it has, skip new
 * frames until a fresh IDR and start again with an empty queue ("resync").
 *  - fresh start: once, 2.5 s after the DSP clock started (the start-up backlog is
 *    the biggest one). A second fresh start at 5 s caused a visible double flicker.
 *  - watchdog: if the delay stays above 350 ms for 2 s (not in the first 6 s, at most
 *    every 30 s) -> resync. Result: ~190-350 ms instead of growing without limit, with
 *    one short flicker when it triggers.
 * Delay = time since clock start - PTS of the frame the DSP just shows. The DSP time
 * update message (0xe7, type 1) carries that PTS at offset 20 in 45 kHz ticks.
 * Resync itself (main loop, live.inc): header again + wait for IDR, but the IDR is only
 * requested once all frames sent before the resync have been shown (g_drain_since),
 * otherwise the new IDR queues up behind the old backlog. Fallback after 2.7/2.8 s.
 * NOTE: with logs OFF the DSP debug level drops to 1 after 1 s (see live.inc). The
 * fresh start does not depend on DSP messages; whether the type 1 messages (and thus
 * the watchdog/drain) still arrive at level 1 was not verified in the car. */
static volatile uint32_t g_drain_since;   /* now_us() low 32 bits at resync, 0 = no drain pending */
static int g_fresh;                       /* fresh starts done in this DSP session */
static uint32_t g_last_shown, g_over_since, g_last_trigger;
static int g_e61dsp;                      /* v2: DSP image of the E61 4.6.11 (see live.inc) */
static volatile int32_t g_delay_last;     /* v3: last measured display delay (us), for STAT */
/* v4.6.1: start-up clock hold (live.inc) moves our clock origin by g_cadj32 us; the delay is measured on
   the same (adjusted) timeline the PTS use. g_dsum/g_dn = sum/count of delays (ms) for the vtrim second. */
static volatile uint32_t g_cadj32;
static volatile int32_t g_dsum_ms; static volatile uint32_t g_dn;
static void fresh_start_check(void)
{
    if (!g_clk) { g_fresh = 0; return; }
    if (g_e61dsp) return;      /* no start-up backlog there (short prefill); a fresh start only flickers */
    if (g_fresh >= 1 || now_us() - g_clk_us < 2500000u) return;
    g_fresh++; g_resync = 1;
    lg("FRESH START %d", g_fresh);
}
static void backlog_watch(const unsigned char *b, unsigned n)
{
    uint32_t now, elapsed, shown45, shown, since; int32_t delay;
    if (!g_clk || n < 24) return;
    now = (uint32_t)now_us(); elapsed = now - (uint32_t)g_clk_us - g_cadj32;
    if ((int32_t)elapsed < 0) return;
    memcpy(&shown45, b + 20, 4);
    if (!shown45 || shown45 == g_last_shown) return;          /* only when a new frame is shown */
    g_last_shown = shown45;
    shown = (uint32_t)((uint64_t)shown45 * 1000u / 45u);       /* 45 kHz -> us */
    if (shown > elapsed + 1000000u) return;                     /* implausible */
    delay = (int32_t)(elapsed - shown);
    since = g_drain_since;
    if (since) {                                                /* resync pending */
        if (now - since >= 2700000u) { g_drain_since = 0; lg("DRAIN %d (timeout)", (int)delay); return; }
        if ((int32_t)shown >= (int32_t)(since - (uint32_t)g_clk_us) - 100000) {
            if (g_ring) g_ring->want_idr = IDR_R_DRAIN;         /* backlog shown -> fresh IDR now */
            g_drain_since = 0; lg("DRAIN %d", (int)delay);
        }
        return;
    }
    g_delay_last = delay;
    g_dsum_ms += delay / 1000; g_dn++;
    /* v3: no backlog resync on the E61 DSP image. v2 car log (3 long sessions): RESYNC
       every 30 s (13x), measured delay 1.7 -> 4.6 -> 5.9 -> 7.4 -> 9.1 s, every DRAIN
       ended "(timeout)" and the delay after the fresh IDR was never lower than before:
       this DSP's time message does not show a frame queue that a resync could empty,
       but each resync froze the picture ~3.5 s (85 frames skipped) = the periodic
       "re-connect" flicker. The delay is only reported in STAT now. */
    if (g_e61dsp) return;
    if (elapsed < 6000000u) return;
    if (delay <= 350000) { g_over_since = 0; return; }
    if (!g_over_since) { g_over_since = now; return; }
    if (now - g_over_since < 2000000u || now - g_last_trigger < 30000000u) return;
    g_last_trigger = now; g_over_since = 0; g_resync = 1;
    lg("BACKLOG %d us", (int)delay);
}

/* ---------------- v4.5.2: classified DSP text messages (dspdbg.txt) ----------------
 * DSP print levels (disassembly of the car's dvd_dm642.bin, tools/dsp-re): CreateDecoder,
 * "Stream error AssembleDataToDecode", "Header decode error" = 10; "Waiting for complete frame",
 * "... force discontinuity", EOS/End of Stream, "Show Vid Late/no pts", skip lines, "Ready to
 * start", "cmd_msg.cmd" = 30; "Clk Start ..." = 60; per-frame "Vid Early/Late" = 80, "avSync:
 * ref, apts" = 100. v1..v4.5.1 drop the DSP to level 1 one second after the clock starts, so
 * no mid-session DSP error was ever visible. With dspdbg.txt the level stays N all session and
 * every text message is classified here (logger thread only; the video path never waits):
 * the first 3 of each class per DSP session (all of the rare/critical classes, max 8 lines/s)
 * as "DSPT <class> <text>", and one "DSPM" summary per second: messages/s by class, DSP CPU load
 * (max of the "(NNN%)" field), host-side queue losses. Compare DSPM total with "V4 VID shown=". */
static const struct { const char *pat, *name; int crit; } g_dcls[] = {
    {"Clk Start", "clkstart", 1}, {"State ", "vstate", 1}, {"cmd_msg.cmd", "cmd", 1},
    {"Stream Startup error", "starterr", 1}, {"Stream error", "streamerr", 1}, {"Header decode error", "hdrerr", 1},
    {"Video Decode Error", "decerr", 1}, {"Bad Frame", "badframe", 1}, {"bad picture type", "badpic", 1},
    {"force discontinuity", "forcedisc", 1}, {"tail discontinuity", "taildisc", 1},
    {"Waiting for complete frame", "waitframe", 0}, {"EOS", "eos", 1}, {"End of S", "endof", 1},
    {"eos ", "eos2", 1}, {"Ready to start", "ready", 1}, {"Re-Init Decoder", "reinit", 1},
    {"Restart VPORT", "vport", 1}, {"Invalid video format", "badfmt", 1}, {"SyncPoints OVERFLOW", "syncovf", 1},
    {"Repeated MRA", "mrarep", 1}, {"SEM_fill", "semtimeout", 1}, {"MBX_streamInput timeout", "mbxtimeout", 1},
    {"Pipe ES buffer is Full", "pipefull", 1}, {"Pipe is primed", "primed", 1}, {"AVPipeReady", "pipeready", 1},
    {"Non I frame has PTS", "nonI", 0}, {"Show Vid no pts", "nopts", 0}, {"Show Vid Late", "showlate", 0},
    {"Vid Early", "early", 0}, {"Vid Late", "late", 0}, {"skip frame at output", "outskip", 1},
    {"Skip frame", "decskip", 1}, {"Skip %d", "skipn", 1}, {"Skip ", "skip", 1}, {"Repeat ", "repeat", 1},
    {"SyncOffCount", "syncoff", 1}, {"Discard", "discard", 1}, {"discard", "discard2", 1},
    {"underflow", "underflow", 0}, {"EVT_TIME", "timeevt", 0}, {"CreateDecoder", "create", 0},
    {"avSync", "avsync", 0}, {"Frame set to black", "black", 1}, {"Wait from frame", "waitdisp", 0},
};
#define DCLS_N (sizeof g_dcls / sizeof g_dcls[0])
static unsigned g_dc_sec[DCLS_N + 1], g_dc_ses[DCLS_N + 1], g_dc_tot, g_dc_bin, g_dc_load, g_dc_lines, g_dc_lost;
static uint64_t g_dc_t0;
static void dsp_cls_reset(void) { memset(g_dc_ses, 0, sizeof g_dc_ses); }   /* new DSP session */
static volatile uint32_t g_dsp_clkstart32;   /* v4.6.1: (uint32) now_us() when "Clk Start" arrived (ASTAT clkoff), 0 = not seen */
static void dsp_cls(const char *txt)
{
    unsigned c, show; const char *p;
    for (c = 0; c < DCLS_N; c++) if (strstr(txt, g_dcls[c].pat)) break;
    g_dc_sec[c]++; g_dc_tot++;
    if (c == 0 && !g_dsp_clkstart32) { uint32_t t = (uint32_t)now_us(); g_dsp_clkstart32 = t ? t : 1u; }   /* v4.6.1: g_dcls[0] = "Clk Start" */
    for (p = txt; (p = strchr(p, '(')) != 0; p++)            /* "(035%)" = DSP CPU load */
        if (p[1] >= '0' && p[1] <= '9' && p[2] >= '0' && p[2] <= '9' && p[3] >= '0' && p[3] <= '9' && p[4] == '%') {
            unsigned l = (unsigned)((p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0'));
            if (l > g_dc_load) g_dc_load = l;
            break;
        }
    show = g_dc_ses[c]++ < 3 || (c < DCLS_N && g_dcls[c].crit);
    if (show && g_dc_lines < 8) { g_dc_lines++; lg("DSPT %s %s", c < DCLS_N ? g_dcls[c].name : "other", txt); }
}
static void dsp_cls_tick(void)
{
    uint64_t now = now_us(); char b[340]; unsigned c, o; 
    if (!g_dbg_keep || now - g_dc_t0 < 1000000u) return;
    o = (unsigned)snprintf(b, sizeof b, "DSPM %u/s text, %u/s bin, load max %u%%, host lost %u |", g_dc_tot, g_dc_bin, g_dc_load, g_dc_lost);
    for (c = 0; c <= DCLS_N && o < sizeof b - 24; c++)
        if (g_dc_sec[c]) o += (unsigned)snprintf(b + o, sizeof b - o, " %s=%u", c < DCLS_N ? g_dcls[c].name : "other", g_dc_sec[c]);
    if (g_dc_tot || g_dc_bin || g_dc_lost) lg("%s", b);
    memset(g_dc_sec, 0, sizeof g_dc_sec); g_dc_tot = g_dc_bin = g_dc_load = g_dc_lines = g_dc_lost = 0; g_dc_t0 = now;
}
static void mq_drain(void)
{
    for (;;) {
        unsigned char b[MQ_SZ]; unsigned n, size, i, k = 0; char txt[MQ_SZ + 1]; uint32_t type = 0, code = 0;
        pthread_mutex_lock(&mqmu);
        if (mq_r == mq_w) { pthread_mutex_unlock(&mqmu); break; }
        i = mq_r % MQ_N; n = mq[i].n; size = mq[i].size; memcpy(b, mq[i].b, n); mq_r++;
        pthread_mutex_unlock(&mqmu);
        if (n >= 0x14) { memcpy(&type, b + 0x0c, 4); memcpy(&code, b + 0x10, 4); }
        for (i = 0x10; i < n; i++)
            if (b[i] >= 32 && b[i] < 127) txt[k++] = (char)b[i]; else if (k && txt[k-1] != ' ') txt[k++] = ' ';
        txt[k] = 0;
        /* v4.5.2: at level 60 the E61 DSP prints "Clk Start ..." lines that carry "StartRefClk"
           as their function name; v4.5.1 (level 10/1) never saw them on E61, so they must not
           start our clock there (identical behaviour). */
        if (!g_clk && !(g_dbg_keep && g_e61dsp) && (strstr(txt, "StartRefClk") || strstr(txt, "AVPipeReady"))) {
            g_clk_us = now_us(); g_clk = 1; lg("CLOCK STARTED (DSP pipe ready) -> live PTS");
        }
        if (!g_afull && !(g_dbg_keep && g_e61dsp) && strstr(txt, "Audio Pipe ES buffer is Full")) { g_afull = 1; lg("AUDIO PIPE FULL seen"); }
        if (n > 6 && b[6] == 0xe7 && type == 1) backlog_watch(b, n);
        if (n > 6 && b[6] == 0xe7 && type == 3) lg("DSP AVP_EVENT_ERROR code=%u", (unsigned)code);
        else if (n > 6 && b[6] == 0xe7 && type == 4) lg("DSP AVP_EVENT_STARTED");
        else if (n > 6 && b[6] == 0xe7 && type == 5) lg("DSP AVP_EVENT_STOPPED");
        else if (type == 1) {
            if (g_dbg_keep) g_dc_bin++;
            if (g_t1_dump < 4) {   /* v4.6.1: raw time messages (offset 20 = PTS on screen, 45 kHz); is the DSP clock in here too? */
                char hx[3 * 48 + 1]; unsigned j, m2 = n < 48 ? n : 48;
                for (j = 0; j < m2; j++) snprintf(hx + 3 * j, 4, "%02x ", b[j]);
                g_t1_dump++; lg("V461 T1 #%d size=%u: %s", g_t1_dump, size, hx);
            }
        }   /* DSP progress messages (~20/s, binary payload): not logged */
        else if (k > 3 && g_dbg_keep) dsp_cls(txt);
        else if (k > 3) lg("DSP(%02x/%u size=%u) %s", n > 6 ? b[6] : 0, (unsigned)type, size, txt);
        else lg("DSP msg id=0x%02x type=%u size=%u", n > 6 ? b[6] : 0, (unsigned)type, size);
    }
    if (mq_lost) { if (g_dbg_keep) g_dc_lost += mq_lost; else lg("DSP msgs lost=%u", (unsigned)mq_lost); mq_lost = 0; }
}
static void *logger(void *u)
{
    unsigned ticks = 0; (void)u;
    while (!g_quit) {
        mq_drain(); dsp_cls_tick(); fresh_start_check(); usleep(50000);
        if (++ticks >= AAP_LOG_FLUSH_MS / 50) { ticks = 0; lg_flush(); }
    }
    mq_drain(); lg_flush(); return 0;
}
/* SIGSEGV/SIGBUS: async-safe line with fault address, then exit 139. */
static int g_logfd = -1;
static void hexw(char *o, unsigned v) { int i; for (i = 7; i >= 0; i--) { o[i] = "0123456789abcdef"[v & 15]; v >>= 4; } }
static void on_fault(int sig, siginfo_t *si, void *ctx)
{
    char b[64] = "CRASH sig=00 addr=0x00000000 pc?\n"; (void)ctx;
    b[10] = (char)('0' + sig / 10); b[11] = (char)('0' + sig % 10);
    hexw(b + 20, si ? (unsigned)si->si_addr : 0);
    if (g_logfd >= 0) write(g_logfd, b, 33);
    _exit(139);
}

/* 128-byte command block, checksum = sum of words over header+payload (4-aligned) */
static int send_cmd(const char *name, unsigned id, const void *payload, unsigned len)
{
    uint32_t b[32]; unsigned char *c = (unsigned char *)b; unsigned al = (len + 3) & ~3u, i; uint32_t sum = 0; int rc;
    memset(b, 0, sizeof b);
    c[2] = 0xff; c[3] = 0xff; c[4] = 0xad; c[6] = (unsigned char)id; c[7] = (unsigned char)(id >> 8);
    c[8] = 2; c[10] = (unsigned char)len; c[11] = (unsigned char)(len >> 8);
    if (len) memcpy(c + 12, payload, len);
    for (i = 0; i < (al + 12) / 4; i++) sum += b[i];
    memcpy(c + 12 + al, &sum, 4);
    rc = dspipc_sendmessage(d.cmd, al + 0x10, b);
    lg("CMD %s id=0x%x len=%u rc=%d", name, id, len, rc);
    return rc;
}
static int cmd_u32(const char *name, unsigned id, uint32_t v) { return send_cmd(name, id, &v, 4); }

static int dsp_open(void)
{
    int rc; unsigned char lvl[4] = {(unsigned char)g_dbglvl, 0, 0, 0};
    rc = dspipc_create("/dev/dspipc/dm642.0/", &d.h); lg("dspipc_create rc=%d h=%p", rc, d.h); if (rc) return -1;
    rc = dspipc_alloc(d.h, 0x840c, &d.mem); lg("dspipc_alloc rc=%d ptr=%p id=%d", rc, (void *)d.mem.ptr, d.mem.id); if (rc) return -1;
    d.have_mem = 1; memset(d.mem.ptr, 0xff, 0x840c);
    rc = dspipc_opencommandchannel_prio(d.h, 0x15, on_cmd, &d, &d.dbg, 10); lg("open dbg 0x15 rc=%d", rc);
    rc = dspipc_opencommandchannel_prio(d.h, 0x14, on_cmd, &d, &d.cmd, 10); lg("open cmd 0x14 rc=%d", rc); if (rc) return -1;
    { int t; for (t = 0; t < 20; t++) {   /* v54b: previous session may still hold stream 0x20 */
        rc = dspipc_openstreamchannel_prio(d.h, 0x20, on_strm, on_buf, &d, &d.strm, 10); lg("open stream 0x20 rc=%d try=%d", rc, t);
        if (!rc) break;
        d.strm = 0; usleep(250000); } }
    if (rc) return -1;
    send_cmd("SetDbgLvl", 0x82, lvl, 4);
    send_cmd("GetBinInfo", 0x80, 0, 0);
    return 0;
}
/* v4.5: wait (d.mu held) until *flag is set or ms of CLOCK_MONOTONIC time passed; returns *flag.
 * pthread_cond_timedwait takes an absolute CLOCK_REALTIME deadline; a clock step (GPS time set)
 * could stretch or cut one long wait. Now each deadline is at most 50 ms ahead and the total is
 * counted on the monotonic clock. */
static int wait_flag_locked(volatile int *flag, unsigned ms)
{
    uint64_t t0 = now_us(), lim = (uint64_t)ms * 1000u;
    while (!*flag && now_us() - t0 < lim) {
        struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
        t.tv_nsec += 50000000L; if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; t.tv_sec++; }
        pthread_cond_timedwait(&d.cv, &d.mu, &t);
    }
    return *flag;
}
static int dsp_start(void)
{
    cmd_u32("MuteRampUp", 0xa2, 0x40000);
    cmd_u32("MuteRampDown", 0xa3, 10);
    cmd_u32("MuteTrigger", 0xa4, 0);
    send_cmd("Start", 0xe1, 0, 0);
    pthread_mutex_lock(&d.mu);
    wait_flag_locked(&d.started, 2000);
    pthread_mutex_unlock(&d.mu);
    lg("START wait started=%d", d.started);
    cmd_u32("SetPlaySpeed", 0xed, 100);
    send_cmd("Resume", 0xe8, 0, 0);
    return 0;
}
static void dsp_close(void)
{
    if (d.cmd) { send_cmd("Stop", 0xe2, 0, 0); usleep(300000); if (d.strm) dspipc_drain(d.strm); }
    if (d.strm) dspipc_closechannel(d.strm);
    if (d.cmd) dspipc_closechannel(d.cmd);
    if (d.dbg) dspipc_closechannel(d.dbg);
    if (d.have_mem) dspipc_free(d.h, &d.mem);
    if (d.h) dspipc_destroy(&d.h);
    d.h = d.dbg = d.cmd = d.strm = 0; d.have_mem = 0;
    lg("DSP closed");
}

/* ---------------- packet builder (MmInp* layout) ---------------- */
static struct { uint32_t dlen, n; } pk;
static unsigned char *P(void) { return d.mem.ptr; }
static void pkt_reset(void)
{
    unsigned char *p = P();
    memset(p, 0xff, PKT);
    memcpy(p, "MPEG", 4);
    memset(p + 0x8000, 0, 0x24);
    pk.dlen = pk.n = 0;
}
static int pkt_flush(void)
{
    unsigned char *p = P(); uint32_t v; struct { uint32_t n, flags; struct { uint32_t size, off; int id; } r[8]; } desc;
    int rc, ok;
    if (!pk.n) return 0;
    v = pk.dlen; memcpy(p + 4, &v, 4);
    v = ENT_MAX; memcpy(p + 0x800c, &v, 4);
    memcpy(p + 0x8010, &pk.n, 4);
    v = ++d.mra; memcpy(p + 0x8014, &v, 4);
    memset(&desc, 0, sizeof desc);
    desc.n = 2; desc.flags = 1;
    desc.r[0].size = 0x8000; desc.r[0].off = 0; desc.r[0].id = d.mem.id;
    desc.r[1].size = 0x400;  desc.r[1].off = 0x8000; desc.r[1].id = d.mem.id;
    pthread_mutex_lock(&d.mu); d.buf_back = 0; pthread_mutex_unlock(&d.mu);
    rc = dspipc_senddata(d.strm, &desc);
    if (rc) { lg("senddata mra=%u rc=%d", (unsigned)d.mra, rc); return -1; }
    pthread_mutex_lock(&d.mu);   /* v4.1: 10 -> 3 s (a stalled DSP is handled by live_session) */
    ok = wait_flag_locked(&d.buf_back, 3000); pthread_mutex_unlock(&d.mu);
    if (!ok) { lg("buffer return TIMEOUT mra=%u", (unsigned)d.mra); g_stalled = 2; return -1; }
    if (d.mra <= 3 || d.mra % 300 == 0) lg("PKT mra=%u entries=%u data=%u", (unsigned)d.mra, (unsigned)pk.n, (unsigned)pk.dlen);
    pkt_reset();
    return 0;
}
static int ent(uint32_t a, uint32_t b)
{
    unsigned char *p = P();
    if (pk.n >= ENT_MAX && pkt_flush()) return -1;
    memcpy(p + 0x8024 + 8 * pk.n, &a, 4); memcpy(p + 0x8024 + 8 * pk.n + 4, &b, 4); pk.n++;
    return 0;
}
static int prop(unsigned type, unsigned sub, uint32_t val) { return ent(val, 0x80000000u | (type << 24) | (sub & 0xffffff)); }
static int data(const unsigned char *s, uint32_t len)
{
    while (len) {
        uint32_t room = DATA_MAX - pk.dlen, c;
        if (!room || pk.n >= ENT_MAX) { if (pkt_flush()) return -1; continue; }
        c = len < room ? len : room;
        memcpy(P() + 8 + pk.dlen, s, c);
        if (ent(pk.dlen, c)) return -1;      /* ent may flush only before writing; entry ok */
        pk.dlen += c; s += c; len -= c;
    }
    return 0;
}

/* ---------------- 1 MiB boundary of the DSP video buffer ----------------
 * Car finding (2026-11): the DM642 firmware keeps the video elementary stream in a
 * 1 MiB ring. A NAL unit that straddles the 1 MiB wrap is decoded wrongly: freezes,
 * flicker or block artefacts, and in the log an AVP_EVENT_ERROR roughly every 1-2 min
 * with a static map (small P-frames, so the wrap is hit at regular intervals).
 * Fix: count the stream bytes the DSP stores (avcC + NAL data) and, when a frame ends
 * in the last 60 KB before a 1 MiB boundary, append an H.264 filler NAL (type 12,
 * ignored by the decoder) that runs 4 KB past the boundary. The next frame then always
 * starts behind the boundary, even if the count is a few bytes off. Frames larger than
 * 60 KB could still cross it; with AA at 800x480 none was seen. Result in the car:
 * zero DSP errors over long drives ("PAD <n> -> <pos>" lines in cicaalive.log).
 * The counting (only avcC and NAL bytes, reset at the first packet of a DSP session)
 * is exactly what was tested; it was found empirically, not from DSP documentation. */
#define VBUF_RING   0x100000u        /* DSP video ring size */
#define VBUF_GUARD  0xf000u          /* frame ends closer than this to the wrap -> pad */
#define VBUF_OVER   0x1000u          /* filler runs this far past the wrap */
static uint32_t g_vpos;              /* bytes stored in the DSP video ring this session */
static unsigned char g_filler[VBUF_GUARD + VBUF_OVER];
static int video_data(const unsigned char *s, uint32_t len)
{
    uint32_t rem, pad;
    if (data(s, len)) return -1;
    g_vpos += len;
    rem = (0u - g_vpos) & (VBUF_RING - 1);       /* bytes to the next boundary (0 = on it) */
    if (rem >= VBUF_GUARD) return 0;
    pad = rem + VBUF_OVER;
    memset(g_filler, 0xff, pad);
    g_filler[0] = 0; g_filler[1] = 0;             /* 4-byte NAL length (AVC format), < 64 KB */
    g_filler[2] = (unsigned char)((pad - 4) >> 8); g_filler[3] = (unsigned char)(pad - 4);
    g_filler[4] = 12;                             /* nal_unit_type 12 = filler data */
    g_filler[pad - 1] = 0x80;                     /* rbsp stop bit */
    if (data(g_filler, pad)) return -1;
    g_vpos += pad;
    lg("PAD %u -> %u", (unsigned)pad, (unsigned)g_vpos);
    return 0;
}

/* video stream header, as writer_dm642 emitted for cic_f2 (car_logs/v46 capture) */
static int send_header(const uint8_t *avcc, uint32_t n, unsigned w, unsigned h)
{
    /* exact 92-byte blob from capture (words LE); host pointers at 0x00/0x58 kept */
    static const uint32_t tpl[23] = {
        0x0805f258, 0, 0x00010000, 0, 0, 0, 0, 0x01e00320, 0x00480000, 0x00480000, 0, 1,
        0, 0, 0, 0, 0, 0, 0, 0x00180000, 0x0000ffff, 0x20, 0x0805e1a8 };
    unsigned char blob[92];
    memcpy(blob, tpl, sizeof blob);
    blob[0x1c] = (unsigned char)w; blob[0x1d] = (unsigned char)(w >> 8);
    blob[0x1e] = (unsigned char)h; blob[0x1f] = (unsigned char)(h >> 8);
    memcpy(blob + 0x54, &n, 4);
    if (prop(121, 3, 0) || prop(121, 0x20, 0x80000002u) || prop(121, 0x21, 0x41564331u) ||
        prop(121, 0x24, 0x1f) || prop(30, 0, 2) || data(blob, sizeof blob) ||
        prop(121, 3, 0) || data(avcc, n)) return -1;
    if (d.mra == 0) g_vpos = 0;      /* first packet of this DSP session: empty ring */
    g_vpos += n;
    lg("HEADER avcC=%u %ux%u", (unsigned)n, w, h);
    return 0;
}

/* v52: v51 car: SEI prefill never starts the clock (DSP sits in waitForAudioData).
 * DVD sessions start via "Audio Pipe ES buffer is Full" -> AVPipeReady -> StartRefClk Audio.
 * So we add a silent AAC-LC 48 kHz stereo track (format exactly as writer_dm642 capture
 * car_logs/v46: 0x79/4 select, 0x79/0x20=0x80000004, 0x21='M4AC', 0x22=2, 0x23=48000,
 * 0x1e=1 + 5-byte ASC; frames 0x79/4 + 0x0f PTS us). Frames padded with FIL to 546 B. */
#include "live.inc"
#include "mic.inc"      /* v3.1: "cicaalive mic" = car microphone / speech output helper */

int main(int argc, char **argv)
{
    const char *logp = argc > 2 && argv[2][0] ? argv[2] : 0; int rc;
    clock_gettime(CLOCK_MONOTONIC, &g_t0);
    g_log = logp ? fopen(logp, "a") : 0;
    signal(SIGPIPE, SIG_IGN);
    if (g_log) g_logfd = fileno(g_log);
    { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO;
      sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); }
    { pthread_t lt; pthread_create(&lt, 0, logger, 0); }
    /* v4.4A: CLOCK_MONOTONIC at start, to line this log up with plugin.log / cicaa.log */
    lg("cicaalive " AAP_VERSION " start pid=%d mode=%s mono=%ld.%03ld", getpid(), argc > 1 ? argv[1] : "?", (long)g_t0.tv_sec, (long)(g_t0.tv_nsec / 1000000));
    rc = (argc > 1 && !strcmp(argv[1], "mic")) ? mic_main() : live(0);
    g_quit = 1; usleep(120000); mq_drain();
    lg("cicaalive exit rc=%d", rc);
    lg_flush();
    if (g_log) fclose(g_log);
    return rc;
}
