/* v3.1 MIC1: Android Auto microphone (channel 7) + assistant answer, AA session side.
 * Included by aa_core.c (needs aa_t, send_msg, pb_*, audio_uint, mono_us, aa_audio[]).
 *
 * OPT-IN: nothing here does anything unless mic.txt starts with "on" (mic_cfg() at every
 * service discovery). Without it the phone's MicrophoneRequest gets exactly the v3 answer.
 *
 * Protocol (open-source head units, upstream E9x car test, see docs/HALLAZGOS.md 7):
 *   phone -> ch 7 0x8005 MicrophoneRequest {1 open, 4 max_unacked}
 *   HU    -> ch 7 0x8006 {1 session 0, 2 value: 0 = OK, 1 = refused}
 *   HU    -> ch 7 0x0000 every 32 ms: 8-byte big-endian timestamp (us) + 1024 bytes PCM
 *            (16 kHz mono S16LE); the phone acks with 0x8004.
 *   phone -> ch 7 0x8005 open = 0: end; the answer comes as AA speech on channel 5.
 * Car side (all in the helper "cicaalive mic", spawned here, see aa_mic.h):
 *   capture FACBMIC only while the phone has the microphone open; the plugin (HMI thread)
 *   builds the CIC speech audio connection 0x31 while cicaa_mic_route() says so (that is
 *   what routes the car microphone to FACBMIC and makes FABSDS audible, upstream finding)
 *   and reports it back with cicaa_mic_routed(). The route is kept ~4 s after the phone
 *   closed the mic (and while the answer is still coming), then released; the helper ends.
 * Safety: the mic is only accepted while the plugin says the AA picture is on screen
 * (cicaa_mic_allow), any failure = "refused" to the phone and AA goes on without voice. */
#ifndef CICAA_HOST_TEST
#include <signal.h>
#include <sys/mman.h>
#include "aa_mic.h"
int spawnl(int, const char *, const char *, ...);
pid_t waitpid(pid_t, int *, int);
#define MIC_P_NOWAIT 1          /* as the plugin's proven spawnl(P_NOWAIT) of cicaalive */
#define MIC_WNOHANG  0x0040     /* as the plugin's proven waitpid(..., WNOHANG) */
#endif
enum { MS_OFF = 0, MS_OPENING = 1, MS_STREAM = 2 };
static struct {
    int on, voice, gain, reply, route, dump;     /* mic.txt */
    int up, nofab, autov, det_done;              /* mic-up1218: route=up[-nofab], voice auto-detect */
    int lvl, vconn_log;                          /* mic-up1218: speech level last logged, voice gate last logged */
    unsigned up_w; int up_primed;                /* mic-up1218: ch5 ring write position last seen (primed per connection) */
    unsigned long long up_hold_us, up_voice_us, up_vstart_us;  /* mic-up1218: mic route hold after close, last ch5 activity */
    int st;
    unsigned long long open_us, close_us, tail_us, quit_us, log_us, ch5_us, noallow_us;
    unsigned rpos, sent, acks, drops, opens, refused;
    unsigned ch5_w;
    int pid, holding;
    unsigned long long vs_us;                    /* v4.6.2: last voice-session START (0 = none / ended) */
    unsigned vs_starts, vs_ends;
    int routed_log;
#ifndef CICAA_HOST_TEST
    mic_hdr *h;
#else
    void *h;
#endif
} g_mic;
static volatile int g_mic_allow, g_mic_routed, g_mic_route_want, g_mic_hold;
static volatile int g_speech_lvl, g_voice_conn;   /* mic-up1218: 0 none, 1 mic (0x2E), 2 voice (0x58); 0x58 granted */
/* plugin API (dlsym, optional): 0x31 wanted? / 0x31 state / AA picture on screen.
 * v4.6.2: cicaa_mic_allow bit 0 = AA picture on screen, bit 1 = keep FACBMIC open now
 * (plugin route=cic/auto: the CIC's own speech dialog must not get the mic first); a v4.6.1
 * plugin only ever passes 0/1. */
int cicaa_mic_route(void) { return g_mic_route_want; }
void cicaa_mic_routed(int r) { g_mic_routed = r ? 1 : 0; }
void cicaa_mic_allow(int a) { g_mic_allow = a & 1; g_mic_hold = (a & 3) == 3; }
int cicaa_mic_enabled(void) { return g_mic.on; }
/* mic-up1218 (route=up, upstream josemalm32 dbd16ec/44614cd): speech level the plugin turns into a
 * connection (1 = mic 0x2E, 2 = voice 0x58), and the plugin's report that 0x58 is granted. The helper
 * opens/writes FABNavi only between cicaa_voice_conn(1) and (0) (upstream: a CIC reset when FABNavi
 * was written before 0x58 was granted). */
int cicaa_speech_want(void) { return g_speech_lvl; }
void cicaa_voice_conn(int on)
{
    g_voice_conn = on ? 1 : 0;
#ifndef CICAA_HOST_TEST
    /* review B1: the helper sees the closed gate at once, not only at the next mic_pump pass */
    if (!on && g_mic.h) g_mic.h->want_play = 0;
#endif
}
/* review B1: 1 while the helper still has FABNavi open; the plugin releases 0x58 only after it closed */
int cicaa_voice_busy(void)
{
#ifndef CICAA_HOST_TEST
    return g_mic.h && g_mic.pid && g_mic.h->pb_navi && g_mic.h->play_state == MIC_RUNNING;
#else
    return 0;
#endif
}
/* v4.6.2: the phone's assistant is running: voice session START seen and no END yet (max 60 s),
 * or the phone has the microphone open, or its answer (ch5) played within the last 1.5 s.
 * The plugin turns the next PTT press into "stop" (toggle). */
int cicaa_voice_active(void)
{
    unsigned long long now = mono_us();
    if (g_mic.vs_us && now - g_mic.vs_us < 60000000ULL) return 1;
    if (g_mic.on && g_mic.st != MS_OFF) return 1;
    if (aa_audio[1].active || (g_mic.ch5_us && now - g_mic.ch5_us < 1500000ULL)) return 1;
    return 0;
}
/* ch0 0x0011 VOICE_SESSION_REQUEST {1: 1 = START, 2 = END} (car log v3.1: "08 01" when the
 * assistant opened). Logged always; only the voice-active state above depends on it. */
static void mic_voice_session(aa_t *a, const unsigned char *b, size_t n)
{
    unsigned long st = 0; int present = 0;
    if (audio_uint(b, n, 1, &st, &present) || !present) { hexline(a, "MIC voice session ?", b, n); return; }
    if (st == 1) { g_mic.vs_us = mono_us(); if (!g_mic.vs_us) g_mic.vs_us = 1; g_mic.vs_starts++; }
    else if (st == 2) { g_mic.vs_us = 0; g_mic.vs_ends++; }
    a->lg("MIC AA voice session %s (%lu) starts=%u ends=%u mic st=%d", st == 1 ? "START" : st == 2 ? "END" : "?", st,
          g_mic.vs_starts, g_mic.vs_ends, g_mic.st);
}

static int mic_num(const char *p, const char *key, int lo, int hi, int def)
{
    const char *q = strstr(p, key); int v = 0, any = 0;
    if (!q) return def;
    q += strlen(key);
    while (*q >= '0' && *q <= '9') { v = v * 10 + (*q++ - '0'); any = 1; if (v > 1000) break; }
    return any && v >= lo && v <= hi ? v : def;
}
/* mic-up1218: t at a word start of p (as the plugin's tok(): "xroute=up" is not route=up) */
static int mic_tok(const char *p, const char *t)
{
    const char *q = p;
    while ((q = strstr(q, t)) != 0) { if (q == p || strchr(" ,\t\r\n", q[-1])) return 1; ++q; }
    return 0;
}
/* mic.txt: "on [voice=N] [gain=N] [noreply] [noroute|route=none] [dump]" (lower case after the
 * first word); route=own/cic/auto, hold and stop=... are the plugin's (AAPlugin.cpp) */
static void mic_cfg(aa_t *a)
{
    char b[96]; const char *p = b; int i;
    g_mic.on = 0;
    if (!read_small(AAP_MIC_TXT, b, sizeof b)) return;
    for (i = 0; b[i]; ++i) if (b[i] >= 'A' && b[i] <= 'Z') b[i] = (char)(b[i] - 'A' + 'a');
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (!(p[0] == 'o' && p[1] == 'n' && (p[2] == 0 || p[2] == ' ' || p[2] == '\t' || p[2] == '\r' || p[2] == '\n' || p[2] == ',')))
        return;
#ifdef CICAA_HOST_TEST
    (void)a; return;
#else
    g_mic.on = 1;
    g_mic.voice = mic_num(p, "voice=", 0, 3, 2);
    g_mic.gain = mic_num(p, "gain=", 1, 16, 1);
    g_mic.reply = strstr(p, "noreply") == 0;
    g_mic.route = strstr(p, "noroute") == 0 && strstr(p, "route=none") == 0;
    g_mic.dump = strstr(p, "dump") != 0;
    /* mic-up1218: route=up = upstream mic path (plugin: 0x2E at PTT, 0x58 for the answer on FABNavi);
       route=up-nofab / nofab: no 0x58, no FABNavi. Voice: upstream car log (E9x C1A) had speech on
       FACBMIC voice 1 (BMW "Inp_1 = PAL,FACBMIC,2" is 1-based); without voice=N: 1 + auto-detect. */
    g_mic.up = mic_tok(p, "route=up");
    g_mic.nofab = g_mic.up && (mic_tok(p, "route=up-nofab") || mic_tok(p, "nofab"));
    g_mic.autov = g_mic.up && !mic_tok(p, "voice=");
    if (g_mic.autov) g_mic.voice = 1;
    g_mic.det_done = 0;                                 /* detected once per connection, kept across mic opens */
    g_mic.up_primed = 0; g_mic.up_voice_us = 0;
    a->lg("MIC mic.txt on: voice=%d gain=%d reply=%d route=%d dump=%d (%s)", g_mic.voice, g_mic.gain, g_mic.reply,
          g_mic.route, g_mic.dump, p);
    if (g_mic.up) a->lg("MIC up: route=up%s, FACBMIC voice %d%s", g_mic.nofab ? "-nofab (no 0x58/FABNavi)" : " (mic 0x2E, voice 0x58 on FABNavi)",
                        g_mic.voice, g_mic.autov ? " + auto-detect" : " fixed");
#endif
}

#ifndef CICAA_HOST_TEST
static mic_hdr *mic_shm(void)
{
    int fd; void *m;
    if (g_mic.h) return g_mic.h;
    fd = shm_open(MIC_NAME, O_RDWR | O_CREAT, 0666);
    if (fd < 0) return 0;
    if (ftruncate(fd, (off_t)MIC_BYTES)) { close(fd); return 0; }
    m = mmap(0, MIC_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (m == MAP_FAILED) return 0;
    g_mic.h = (mic_hdr *)m;
    if (g_mic.h->magic != MIC_MAGIC || g_mic.h->ring != MIC_RING) {
        memset(g_mic.h, 0, sizeof *g_mic.h); g_mic.h->ring = MIC_RING; g_mic.h->magic = MIC_MAGIC;
    }
    return g_mic.h;
}
static void mic_reap(aa_t *a)
{
    int st = 0, r;
    if (!g_mic.pid) return;
    r = waitpid(g_mic.pid, &st, MIC_WNOHANG);
    if (r == g_mic.pid || (r < 0 && errno == ECHILD)) {
        a->lg("MIC helper pid %d ended status=0x%x", g_mic.pid, (unsigned)st);
        g_mic.pid = 0; g_mic.quit_us = 0;
        if (g_mic.h) g_mic.h->play_state = MIC_IDLE;             /* review S2: a dead helper plays nothing */
    }
}
static int mic_spawn(aa_t *a)
{
    mic_hdr *h = g_mic.h;
    int i;
    mic_reap(a);
    if (g_mic.pid && !g_mic.quit_us) { h->quit = 0; return 0; }    /* still running: reuse */
    for (i = 0; g_mic.pid && i < 25; ++i) { usleep(20000); mic_reap(a); }   /* was told to quit: let it go */
    if (g_mic.pid) { kill(g_mic.pid, SIGKILL); usleep(20000); mic_reap(a); g_mic.pid = 0; }
    h->quit = 0; h->want_cap = 0; h->want_play = 0;
    h->cap_state = MIC_IDLE; h->play_state = MIC_IDLE; h->cap_err = h->play_err = 0;
    h->beat = 0; h->helper_pid = 0;
    g_mic.pid = spawnl(MIC_P_NOWAIT, AAP_LIVE, AAP_LIVE, "mic",
                       access(AAP_LOGS_ON, F_OK) == 0 ? AAP_MIC_LOG : "", (char *)0);
    a->lg("MIC helper spawn pid=%d", g_mic.pid);
    if (g_mic.pid <= 0) { g_mic.pid = 0; return -1; }
    return 0;
}
#endif

/* 0x8006: session 0, value 0 = OK / 1 = refused (v3 always sent "refused") */
static int mic_answer(aa_t *a, int ok)
{
    pb_t r; memset(&r, 0, sizeof r);
    pb_u(&r, 1, 0); pb_u(&r, 2, ok ? 0 : 1);
    if (!ok) g_mic.refused++;
    return send_msg(a, 7, 0, 0x8006, r.b, r.n) != 0;
}
static void mic_close_capture(aa_t *a, const char *why)
{
    unsigned long long now = mono_us();
#ifndef CICAA_HOST_TEST
    if (g_mic.h && !g_mic.holding) g_mic.h->want_cap = 0;     /* v4.6.2 hold: FACBMIC stays open */
#endif
    if (g_mic.st != MS_OFF) {
        g_mic.close_us = now; g_mic.tail_us = now + 4000000ULL;
        if (g_mic.up) g_mic.up_hold_us = now + 4000000ULL;      /* mic-up1218: mic route held 4 s for the answer */
        a->lg("MIC close (%s): sent=%u acks=%u drops=%u after %u ms, rms v0..3 %u %u %u %u", why, g_mic.sent, g_mic.acks,
              g_mic.drops, (unsigned)((now - g_mic.open_us) / 1000),
#ifndef CICAA_HOST_TEST
              g_mic.h ? (unsigned)g_mic.h->rms[0] : 0, g_mic.h ? (unsigned)g_mic.h->rms[1] : 0,
              g_mic.h ? (unsigned)g_mic.h->rms[2] : 0, g_mic.h ? (unsigned)g_mic.h->rms[3] : 0);
#else
              0, 0, 0, 0);
#endif
    }
    g_mic.st = MS_OFF;
}
static int mic_dispatch(aa_t *a, int id, const unsigned char *b, size_t n)
{
    unsigned long open, mu; int present, has_mu;
    if (id == AV_ACK) { g_mic.acks++; return 0; }
    if (id != 0x8005) { hexline(a, "MIC ch7 unhandled", b, n); return 0; }
    if (audio_uint(b, n, 1, &open, &present) || open > 1) return 1;
    if (!g_mic.on) {      /* v3 behaviour, unchanged */
        pb_t r;
        if (!open) { a->lg("AA microphone CLOSE (no native capture)"); return 0; }
        memset(&r, 0, sizeof r); pb_u(&r, 1, 0); pb_u(&r, 2, 1);
        a->lg("AA microphone OPEN unavailable: native capture not implemented");
        return send_msg(a, 7, 0, 0x8006, r.b, r.n) != 0;
    }
    if (audio_uint(b, n, 4, &mu, &has_mu)) { mu = 0; has_mu = 0; }
    if (!open) { mic_close_capture(a, "phone"); return 0; }
    g_mic.opens++;
    a->lg("MIC phone opens the microphone #%u (max_unacked=%lu, AA on screen=%d)", g_mic.opens, has_mu ? mu : 0UL, g_mic_allow);
    if (g_mic.st == MS_STREAM) return mic_answer(a, 1);        /* already running */
    if (g_mic.st == MS_OPENING) return 0;                      /* answer when ready */
#ifdef CICAA_HOST_TEST
    return mic_answer(a, 0);
#else
    if (!g_mic_allow) { a->lg("MIC refused: AA picture not on screen"); return mic_answer(a, 0); }
    if (!mic_shm()) { a->lg("MIC refused: shm %s failed", MIC_NAME); return mic_answer(a, 0); }
    g_mic.h->voice = (uint32_t)g_mic.voice; g_mic.h->gain = (uint32_t)g_mic.gain; g_mic.h->dump = (uint32_t)g_mic.dump;
    if (mic_spawn(a)) { a->lg("MIC refused: helper not started"); return mic_answer(a, 0); }
    g_mic.h->want_cap = 1;
    g_mic.st = MS_OPENING; g_mic.open_us = mono_us(); g_mic.tail_us = 0;
    g_mic.up_hold_us = 0;
    return 0;
#endif
}
static int mic_active(void) { return g_mic.on && (g_mic.st != MS_OFF || g_mic_route_want || g_mic.pid || g_mic.holding); }

#ifndef CICAA_HOST_TEST
/* mic-up1218 route=up: speech level as upstream speech_tick (want = mic open ? 1 : AA voice ? 2 :
 * hold ? 1 : 0; the answer beats the 4 s post-mic hold and ends it), FABNavi playback gated by 0x58,
 * FACBMIC voice auto-detect (upstream c6b265b/29d5fdb: only while the mic connection is granted). */
static void mic_up_tick(aa_t *a, mic_hdr *h, unsigned long long now)
{
    unsigned w = g_aring ? g_aring->wpos[1] : 0;
    int voice, lvl;
    if (g_aring && !g_mic.up_primed) { g_mic.up_primed = 1; g_mic.up_w = w; }   /* old ring content is not speech now */
    if (g_mic.up_primed && w != g_mic.up_w) { g_mic.up_w = w; g_mic.up_voice_us = now ? now : 1; }
    voice = !g_mic.nofab && g_mic.reply &&
            (aa_audio[1].active || (g_mic.up_voice_us && now - g_mic.up_voice_us < 1000000ULL) || (g_mic.pid && h->play_state == MIC_RUNNING));
    /* review S2: AA voice holds 0x58 (music away) at most 30 s in one go; then off until ch5 is quiet once */
    if (!voice) g_mic.up_vstart_us = 0;
    else if (!g_mic.up_vstart_us) g_mic.up_vstart_us = now ? now : 1;
    else if (now - g_mic.up_vstart_us > 30000000ULL) {
        if (g_mic.lvl == 2) a->lg("MIC up: AA voice > 30 s -> 0x58 dropped until ch5 is quiet");
        voice = 0;
    }
    if (voice) g_mic.up_hold_us = 0;
    if (g_mic.up_hold_us && now >= g_mic.up_hold_us) g_mic.up_hold_us = 0;
    lvl = !g_mic.route ? 0 : g_mic.st != MS_OFF ? 1 : voice ? 2 : g_mic.up_hold_us ? 1 : 0;
    g_speech_lvl = lvl;
    g_mic_route_want = lvl != 0;
    h->pb_navi = lvl == 1 ? 2u : 1u;                                    /* 2: drop the listening beep */
    /* review S1: FABNavi only while the AA picture is on screen, whatever the plugin's gate says */
    h->want_play = (!g_mic.nofab && g_mic.reply && g_voice_conn && g_mic_allow) ? 1u : 0u;
    if (lvl != g_mic.lvl || g_voice_conn != g_mic.vconn_log) {
        a->lg("MIC up: speech level %d -> %d (%s) | 0x58 granted=%d 0x2E granted=%d | st=%d ch5 active=%d play=%u | sent=%u acks=%u | rms v0..3 %u %u %u %u voice %u",
              g_mic.lvl, lvl, lvl == 2 ? "voice -> 0x58/FABNavi" : lvl == 1 ? "mic -> 0x2E" : "none", g_voice_conn, g_mic_routed,
              g_mic.st, aa_audio[1].active, (unsigned)h->play_state, g_mic.sent, g_mic.acks,
              (unsigned)h->rms[0], (unsigned)h->rms[1], (unsigned)h->rms[2], (unsigned)h->rms[3], (unsigned)h->voice);
        g_mic.lvl = lvl; g_mic.vconn_log = g_voice_conn;
    }
    if (g_mic.autov && !g_mic.det_done && g_mic.st == MS_STREAM && g_mic_routed) {
        unsigned v, best = 0; int ok = 1;
        for (v = 1; v < 4; v++) if (h->peak[v] > h->peak[best]) best = v;
        for (v = 0; v < 4; v++) if (v != best && h->peak[v] * 8u > h->peak[best]) ok = 0;
        if (h->peak[best] >= 500u && ok) {
            g_mic.det_done = 1;
            a->lg("MIC up: detected FACBMIC voice %u (peaks %u %u %u %u)%s", best, (unsigned)h->peak[0], (unsigned)h->peak[1],
                  (unsigned)h->peak[2], (unsigned)h->peak[3], best == h->voice ? "" : " -> switching");
            h->voice = best; g_mic.voice = (int)best;
        }
    }
}
#endif
/* every main-loop pass (<= 10 ms while the mic is active) */
static void mic_pump(aa_t *a)
{
#ifdef CICAA_HOST_TEST
    (void)a;
#else
    mic_hdr *h = g_mic.h;
    unsigned long long now;
    unsigned avail, k = 0;
    int hold;
    if (!g_mic.on) { g_mic_route_want = 0; g_speech_lvl = 0; return; }
    /* v4.6.2 hold (plugin route=cic/auto): FACBMIC open while the AA picture is shown, so the
       CIC's own speech dialog (scp) cannot open it first; the phone's mic then starts at once */
    hold = g_mic_hold && g_mic_allow;
    if (hold && !h && mic_shm()) h = g_mic.h;
    if (!h) { g_mic_route_want = 0; g_speech_lvl = 0; return; }
    now = mono_us();
    if (hold != g_mic.holding) {
        if (hold) {
            h->voice = (uint32_t)g_mic.voice; h->gain = (uint32_t)g_mic.gain; h->dump = (uint32_t)g_mic.dump;
            if (mic_spawn(a)) { a->lg("MIC hold: helper not started"); hold = 0; }
            else { h->want_cap = 1; a->lg("MIC hold ON: FACBMIC kept open while AA is on screen"); }
        } else {
            if (g_mic.st == MS_OFF) h->want_cap = 0;
            a->lg("MIC hold OFF (st=%d)", g_mic.st);
        }
        g_mic.holding = hold;
    }
    if (g_mic_routed != g_mic.routed_log) {
        g_mic.routed_log = g_mic_routed;
        a->lg("MIC plugin reports route %s (st=%d) rms v0..3 %u %u %u %u", g_mic_routed ? "UP" : "down", g_mic.st,
              (unsigned)h->rms[0], (unsigned)h->rms[1], (unsigned)h->rms[2], (unsigned)h->rms[3]);
    }
    if (g_mic.st == MS_OPENING) {
        if (h->cap_state == MIC_RUNNING) {
            g_mic.st = MS_STREAM; g_mic.rpos = h->wpos; g_mic.sent = g_mic.acks = g_mic.drops = 0;
            a->lg("MIC capture running after %u ms -> OK to the phone", (unsigned)((now - g_mic.open_us) / 1000));
            if (mic_answer(a, 1)) { mic_close_capture(a, "send failed"); return; }
        } else if (h->cap_state == MIC_FAILED || now - g_mic.open_us > 2500000ULL) {
            a->lg("MIC capture failed (state=%u err=%d) -> refused, AA goes on without voice",
                  (unsigned)h->cap_state, (int)h->cap_err);
            h->want_cap = 0; g_mic.st = MS_OFF;
            mic_answer(a, 0);
        }
    }
    /* AA picture left (MENU, reverse, ...): stop capturing at once, so the CIC's own voice
       control finds FACBMIC free; the phone's assistant then simply times out */
    if (g_mic.st != MS_OFF && !g_mic_allow) {
        if (!g_mic.noallow_us) g_mic.noallow_us = now;
        else if (now - g_mic.noallow_us > 1500000ULL) { g_mic.noallow_us = 0; mic_close_capture(a, "AA picture left"); g_mic.tail_us = 0; }
    } else g_mic.noallow_us = 0;
    if (g_mic.st == MS_STREAM) {
        if (h->cap_state == MIC_FAILED) { mic_close_capture(a, "capture error"); }
        else {
            avail = h->wpos - g_mic.rpos;
            if (avail > 8192u) {                 /* keep the latency <= 0.25 s */
                g_mic.rpos = h->wpos - 4096u; avail = 4096u; g_mic.drops++;
            }
            while (avail >= 1024u && k < 4) {
                /* timestamp = capture time of the packet's first sample (32 bytes per ms) */
                unsigned char m[8 + 1024]; unsigned long long ts = now - (unsigned long long)avail * 1000ULL / 32ULL; int i;
                uint8_t *d = mic_data(h);
                for (i = 7; i >= 0; --i) { m[i] = (unsigned char)ts; ts >>= 8; }
                for (i = 0; i < 1024; ++i) m[8 + i] = d[(g_mic.rpos + (unsigned)i) & (MIC_RING - 1)];
                if (send_msg(a, 7, 0, 0x0000, m, sizeof m)) { mic_close_capture(a, "send failed"); break; }
                g_mic.rpos += 1024u; avail -= 1024u; g_mic.sent++; k++;
            }
        }
    }
    /* reply tail: keep the route while the assistant's answer (ch5) is still coming */
    if (g_mic.st == MS_OFF && g_mic.tail_us) {
        unsigned w = g_aring ? g_aring->wpos[1] : 0;
        if (w != g_mic.ch5_w) { g_mic.ch5_w = w; g_mic.ch5_us = now; }
        if ((aa_audio[1].active || now - g_mic.ch5_us < 1500000ULL || (h->play_state == MIC_RUNNING)) &&
            now - g_mic.close_us < 30000000ULL && g_mic.tail_us < now + 2000000ULL)
            g_mic.tail_us = now + 2000000ULL;
        if (now > g_mic.tail_us) g_mic.tail_us = 0;
    }
    if (g_mic.up) mic_up_tick(a, h, now);
    else {
        g_mic_route_want = g_mic.route && (g_mic.st != MS_OFF || g_mic.tail_us != 0);
        h->want_play = (g_mic.reply && g_mic_route_want && g_mic_routed) ? 1u : 0u;
        h->pb_navi = 0u;                                /* FABSDS as before */
    }
    if (now - g_mic.log_us > (g_mic.st != MS_OFF || g_mic.tail_us ? 2000000ULL : 10000000ULL) &&
        (g_mic.st != MS_OFF || g_mic.tail_us || g_mic.pid)) {
        g_mic.log_us = now;
        a->lg("MIC st=%d hold=%d vs=%d cap=%u play=%u route want=%d up=%d | sent=%u acks=%u drops=%u | rms v0..3 %u %u %u %u | reads=%u err=%u frags=%u perr=%u beat=%u",
              g_mic.st, g_mic.holding, g_mic.vs_us != 0, (unsigned)h->cap_state, (unsigned)h->play_state, g_mic_route_want, g_mic_routed,
              g_mic.sent, g_mic.acks, g_mic.drops, (unsigned)h->rms[0], (unsigned)h->rms[1], (unsigned)h->rms[2],
              (unsigned)h->rms[3], (unsigned)h->cap_reads, (unsigned)h->cap_errs, (unsigned)h->play_frags,
              (unsigned)h->play_errs, (unsigned)h->beat);
    }
    /* helper no longer needed: ask it to exit, kill it after 2 s */
    if (g_mic.pid) {
        mic_reap(a);
        if (g_mic.pid && g_mic.st == MS_OFF && !g_mic.tail_us && !g_mic_route_want && !g_mic.holding) {
            if (!g_mic.quit_us) { h->quit = 1; g_mic.quit_us = now ? now : 1; }
            else if (now - g_mic.quit_us > 2000000ULL) {
                a->lg("MIC helper pid %d did not exit -> kill", g_mic.pid);
                kill(g_mic.pid, SIGKILL); g_mic.quit_us = now;
            }
        }
    }
#endif
}
/* session end: release everything, wait <= 1.5 s for the helper */
static void mic_end(aa_t *a)
{
#ifndef CICAA_HOST_TEST
    int i;
    g_mic.holding = 0;
    mic_close_capture(a, "session end");
    g_mic.tail_us = 0; g_mic_route_want = 0; g_speech_lvl = 0; g_mic.up_hold_us = 0; g_mic.lvl = 0;
    if (g_mic.h) { g_mic.h->want_cap = 0; g_mic.h->want_play = 0; g_mic.h->quit = 1; }
    for (i = 0; g_mic.pid && i < 30; ++i) { usleep(50000); mic_reap(a); }
    if (g_mic.pid) { a->lg("MIC helper pid %d still running at session end -> kill", g_mic.pid); kill(g_mic.pid, SIGKILL); usleep(50000); mic_reap(a); }
#else
    (void)a;
#endif
    g_mic.st = MS_OFF;
}
