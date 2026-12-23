/* v4.6.8: the REAL player code (cicaalive.c + live.inc: live, live_session, live_once) against a simulated DSP,
 * phone and clock. Time is virtual (only usleep moves it), everything runs in one thread = repeatable.
 * Simulated DSP: returns buffers at once, shows each frame when its PTS is due, sends the time message, and shows
 * nothing more after 49710 frames of one session (the car's break, taken at its worst: a full stop).
 * Not simulated: the real DSP's start-up time, decoder, libcicaa's ACK window.
 * Built by sesschange_host_test.sh from a copy of the sources with the car paths moved to a temp dir. */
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
#include <sys/wait.h>
static uint64_t g_v = 100000000u;      /* virtual us */
static void step(uint64_t us);
static int v_clock(clockid_t c, struct timespec *t) { (void)c; g_v += 1; t->tv_sec = (time_t)(g_v / 1000000u); t->tv_nsec = (long)(g_v % 1000000u) * 1000; return 0; }
static int v_usleep(unsigned us) { step(us); return 0; }
static unsigned v_sleep(unsigned s) { step(s * 1000000ull); return 0; }
static int v_shm(const char *n, int fl, int mode) { return open(strstr(n, "live") ? TDIR "/ring_v" : TDIR "/ring_a", fl, mode); }
static int v_cwait(void *c, pthread_mutex_t *m, const void *t) { (void)c; (void)t; pthread_mutex_unlock(m); step(50000); pthread_mutex_lock(m); return 0; }
#define clock_gettime v_clock
#define usleep v_usleep
#define sleep v_sleep
#define shm_open v_shm
#define pthread_cond_timedwait v_cwait
#define main player_main
#include "cicaalive.c"
#undef main

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); g_bad++; } } while (0)
#define BREAK_FR 49710u
#define N_SESS 64
static int g_bad;
static struct { uint64_t t_open, t_close, t_first; unsigned frames, idr_first, hdr, au_real, au_back; uint32_t pts0, pts_max; } S[N_SESS];
static int g_ns, g_isopen, g_resets, g_stop_on_close, g_idr_reqs;
static uint64_t g_end, g_vfr, g_au, g_idr_at; static uint64_t g_dsp0; static uint32_t g_seq;
static uint32_t g_q[4096]; static unsigned g_qr, g_qw, g_curch;
static int g_music; static uint64_t g_quiet_from, g_quiet_to;   /* silent stretch in the music */
static unsigned g_fps = 25;

static void ring_put(ring_hdr *r, int idr)
{
    static const uint8_t kCfg[16] = { 1, 0x42, 0x80, 0x1f, 0xff, 0xe1, 0, 4, 0x67, 1, 2, 3, 1, 0, 1, 0x68 };
    uint8_t *b = (uint8_t *)(r + 1); uint32_t len = idr ? 20000 : 1500, need = (uint32_t)(sizeof(ring_rec) + len + 3) & ~3u, w = r->wpos; ring_rec h;
    if (idr) { memcpy(r->cfg, kCfg, sizeof kCfg); r->cfg_len = sizeof kCfg; r->cfg_gen++; }
    if (r->size - w < need + sizeof h) { if (r->size - w >= sizeof h) { h.kind = REC_WRAP; memcpy(b + w, &h, sizeof h); } w = 0; }
    memset(&h, 0, sizeof h); h.kind = REC_FRAME; h.len = len; h.idr = (uint32_t)idr; h.seq = ++g_seq; h.pts_us = g_v;
    memcpy(b + w, &h, sizeof h); memset(b + w + sizeof h, 0, len); b[w + sizeof h + 3] = 0xf0; b[w + sizeof h + 4] = idr ? 0x65 : 0x41;
    r->fc_put = g_seq; r->frames_in++; r->wpos = (w + need) % r->size;
}
static void au_put(aring_hdr *a)
{
    static uint8_t au[1367]; uint8_t *d = aring_data(a, 0); uint32_t i; int quiet = g_v >= g_quiet_from && g_v < g_quiet_to;
    au[0] = 1365 & 255; au[1] = 1365 >> 8; memset(au + 2, 0x55, 1365);
    if (quiet) memcpy(au + 2, aac_sil, 64);
    else { au[2] = 0x21; au[3] = 0x1a; au[4] = 0x94; au[5] = 0xc5; au[6] = 0xfc; }
    for (i = 0; i < sizeof au; i++) d[(a->wpos[0] + i) & (ARING_CH - 1)] = au[i];
    a->wpos[0] += sizeof au;
}
static void dsp_msg(uint32_t type, uint32_t v)
{ unsigned char m[24] = {0}; m[6] = 0xe7; memcpy(m + 12, &type, 4); memcpy(m + 20, &v, 4); on_cmd(0, sizeof m, m, &d); }
static void step(uint64_t us)
{
    uint64_t end = g_v + us; static uint64_t flushed;
    while (g_v < end) {
        g_v += end - g_v < 2000 ? end - g_v : 2000;
        if (g_ring) {
            if (g_ring->want_idr) { g_ring->want_idr = 0; g_idr_reqs++; g_idr_at = g_v + 400000; }
            if (g_v >= g_vfr) { int idr = g_idr_at && g_v >= g_idr_at; if (idr) g_idr_at = 0; ring_put(g_ring, idr); g_vfr = (g_vfr ? g_vfr : g_v) + 1000000 / g_fps; }
        }
        if (g_ar && g_music) while (g_v >= g_au) { au_put(g_ar); g_au = (g_au ? g_au : g_v) + 21333; }
        if (g_isopen && g_dsp0 && S[g_ns - 1].frames < BREAK_FR) {
            uint32_t last = 0;
            while (g_qr != g_qw && g_dsp0 + g_q[g_qr % 4096] <= g_v) last = g_q[g_qr++ % 4096];
            if (last) dsp_msg(1, (uint32_t)((uint64_t)last * 45 / 1000));
        }
        if (g_end && g_v >= g_end) { FILE *f = fopen(AAP_STOP, "w"); if (f) fclose(f); }
    }
    mq_drain();
    if (g_v - flushed > 500000) { flushed = g_v; lg_flush(); }
}
int dspipc_create(const char *p, void **h) { (void)p; *h = &d; if (g_ns < N_SESS) g_ns++; else abort(); memset(&S[g_ns - 1], 0, sizeof S[0]); S[g_ns - 1].t_open = g_v; g_isopen = 1; g_dsp0 = 0; g_qr = g_qw = 0; return 0; }
int dspipc_destroy(void **h) { *h = 0; g_isopen = 0; S[g_ns - 1].t_close = g_v; if (g_stop_on_close) g_end = 1, step(2000); return 0; }
int dspipc_alloc(void *h, unsigned n, dsp_mem *m) { static unsigned char b[0x840c]; (void)h; (void)n; m->ptr = b; m->id = 1; return 0; }
int dspipc_free(void *h, dsp_mem *m) { (void)h; (void)m; return 0; }
int dspipc_opencommandchannel_prio(void *h, int c, cmd_cb cb, void *u, void **ch, int p) { (void)h; (void)c; (void)cb; (void)u; (void)p; *ch = &d; return 0; }
int dspipc_openstreamchannel_prio(void *h, int c, cmd_cb m, buf_cb b, void *u, void **ch, int p) { (void)h; (void)c; (void)m; (void)b; (void)u; (void)p; *ch = &d; return 0; }
int dspipc_closechannel(void *c) { (void)c; return 0; }
int dspipc_drain(void *c) { (void)c; return 0; }
int dspipc_sendmessage(void *c, unsigned n, void *m) { (void)c; (void)n; if (((unsigned char *)m)[6] == 0xe1) dsp_msg(4, 0); return 0; }
int dspipc_senddata(void *c, void *desc)
{
    const unsigned char *p = d.mem.ptr; uint32_t n, i, a, b, pts = 0; int ch = 0, is_vid = 0; (void)c; (void)desc;
    if (!g_isopen) { puts("FAIL data into a closed session"); g_bad++; return -1; }
    memcpy(&n, p + 0x8010, 4);
    for (i = 0; i < n; i++) {
        memcpy(&a, p + 0x8024 + 8 * i, 4); memcpy(&b, p + 0x8028 + 8 * i, 4);
        if (b & 0x80000000u) {
            unsigned t = (b >> 24) & 0x7f, sub = b & 0xffffff;
            if (t == 121 && sub == 3) ch = 3; else if (t == 121 && sub == 4) ch = 4;
            if (t == 121 && sub == 0x21 && a == 0x41564331u) S[g_ns - 1].hdr++;
            if (t == 14) { pts = a; is_vid = 1; }
            if (t == 15 && !g_dsp0) g_dsp0 = g_v + 327000;
        } else if (is_vid && ch == 3) {
            const unsigned char *f = p + 8 + a;
            if (!S[g_ns - 1].frames++) { S[g_ns - 1].idr_first = f[4] == 0x65 && S[g_ns - 1].hdr; S[g_ns - 1].t_first = g_v; S[g_ns - 1].pts0 = pts; }
            if (pts > S[g_ns - 1].pts_max) S[g_ns - 1].pts_max = pts;
            g_q[g_qw++ % 4096] = pts; is_vid = 0;
        } else if (ch == 4 && b == 1365) S[g_ns - 1].au_real++;
    }
    g_curch = (unsigned)ch; on_buf(0, 0, &d); return 0;
}
int spawnl(int m, const char *p, const char *a, ...) { (void)m; (void)p; (void)a; g_resets++; return 1; }
#undef waitpid
pid_t waitpid(pid_t p, int *st, int o) { (void)o; *st = 0; return p; }

static int logged(const char *s) { static char b[1 << 25]; FILE *f = fopen(TDIR "/log", "r"); size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0; int c = 0; char *q = b; b[n] = 0; if (f) fclose(f); while ((q = strstr(q, s))) { c++; q++; } return c; }
int main(int argc, char **argv)
{
    /* argv: name vsess|- seconds music(0/1) quiet_from quiet_len stop_on_close */
    const char *t = argv[1]; struct stat sb; int i; uint32_t gap, gmax = 0; (void)argc;
    if (strcmp(argv[2], "-")) { FILE *f = fopen(AAP_VSESS_TXT, "w"); fputs(argv[2], f); fclose(f); }
    g_music = atoi(argv[4]); g_quiet_from = g_v + strtoull(argv[5], 0, 10) * 1000000u; g_quiet_to = g_quiet_from + strtoull(argv[6], 0, 10) * 1000u;
    g_stop_on_close = atoi(argv[7]);
    g_log = fopen(TDIR "/log", "w"); clock_gettime(CLOCK_MONOTONIC, &g_t0);
    g_ring = ring_open(); g_ar = aring_open(); if (g_ar) { g_ar->codec0 = 2; g_ar->active[0] = (uint32_t)g_music; g_ar->gen[0] = 1; }
    g_end = g_v + strtoull(argv[3], 0, 10) * 1000000u;
    live(0); mq_drain(); lg_flush();
    for (i = 0; i < g_ns; i++) {
        if (i + 1 < g_ns) { gap = (uint32_t)(S[i + 1].t_first - S[i].t_close) / 1000u; if (gap > gmax) gmax = gap; }
        if (g_ns < 8) printf("  session %d: %u s, %u frames, %u music AUs, PTS %u..%u ms\n", i + 1, (unsigned)((S[i].t_close - S[i].t_open) / 1000000u), S[i].frames, S[i].au_real, S[i].pts0 / 1000u, S[i].pts_max / 1000u);
        if (S[i].frames) CHECK(S[i].idr_first && S[i].hdr >= 1 && S[i].pts0 == 0);         /* header + IDR first, PTS from 0 */
        if (S[i].frames > 200 && g_music) CHECK(S[i].au_real > 200);                       /* music is back in every session */
    }
    printf("%s: %d sessions, planned %d, stalls %d, reboots %d, longest close->first frame %u ms (simulated)\n", t, g_ns, logged("V468 PLANNED"), logged("DSP STALL kind"), g_resets, gmax);
    CHECK(stat(AAP_VSESS_TXT, &sb) != 0);                                                  /* a test setting never stays */
    if (!strcmp(t, "off")) {                                                               /* negative control: the simulated break is seen */
        CHECK(!logged("V468 PLANNED") && logged("DSP STALL kind") >= 1 && g_resets >= 1);
        return g_bad != 0;
    }
    for (i = 0; i < g_ns; i++) CHECK(S[i].frames < BREAK_FR);
    {   rec_state st; rec_load(&st); CHECK(!st.last && !st.n && !st.nreb && !st.last_reboot); }   /* no recovery state written */
    CHECK(!logged("DSP STALL") && !g_resets && !logged("WEDGED") && !logged("RECOVERY"));
    if (!strcmp(t, "music")) CHECK(g_ns == 3 && logged("limit close") == 2);
    if (!strcmp(t, "silence")) CHECK(g_ns == 2 && logged("silence in the music") == 1 && S[0].t_close - S[0].t_open < 1503000000u && S[0].t_close - S[0].t_open > 1499000000u);
    if (!strcmp(t, "nomusic")) CHECK(logged("no music or voice") == 2 && g_ns == 3);
    if (!strcmp(t, "test90")) CHECK(logged("V468 PLANNED") == 20 && g_ns == 21);            /* expires after 20 */
    if (!strcmp(t, "stop")) CHECK(g_ns == 1 && logged("V468 PLANNED") == 1);                /* AA left during the change: no new session */
    return g_bad != 0;
}
