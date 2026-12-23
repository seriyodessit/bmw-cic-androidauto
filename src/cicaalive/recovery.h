/* v4.4A: DSP stall recovery policy and the "time since last shown frame" helper.
 * Pure functions (no I/O) so tools/open/test/recovery_host_test.c can check them on the host.
 *
 * Why (car-logs-v4.3-test1, cicaalive.log):
 *  - 16 of the 20 "nothing shown" stalls printed 4294895..4294966 ms = 2^32 us minus 1..72 ms:
 *    g_shown_last_us is written by the dspipc callback thread AFTER the main loop sampled `now`
 *    (the audio pkt_flush in between waits for the DSP), so (uint32_t)now - g_shown_last_us
 *    went negative -> "stall"; in 14 of them the DSP showed 23.4-24.9 fps (V4 VID line before).
 *    rec_age_us() takes a fresh time and clamps a negative age to 0.
 *  - every stall rebooted the DSP or opened a new session at once -> a restart every ~4.3 s
 *    for the rest of the drive. rec_decide() spaces recoveries (backoff) and reboots at most
 *    once per REC_REBOOT_GAP_S, shared by all cicaalive runs (state in /dev/shmem). */
#ifndef AAP_RECOVERY_H
#define AAP_RECOVERY_H
#include <stdint.h>

/* age in us of a timestamp written by another thread; never negative */
static uint32_t rec_age_us(uint32_t now_us32, uint32_t then_us32)
{
    int32_t a = (int32_t)(now_us32 - then_us32);
    return a > 0 ? (uint32_t)a : 0u;
}

#define REC_WINDOW_S     120   /* a stall more than this after the previous one starts a new series */
#define REC_REBOOT_GAP_S 10    /* v4.5: at least 10 s between two DSP reboots (all cicaalive runs); v4.4A 30 */
#define REC_WAIT_MAX_MS  10000u /* v4.5: no wait longer than 10 s (the DSP is closed meanwhile: no video, no AA audio) */
#define REC_PAUSE_AFTER  5     /* v4.5.1: this many reboots ...                                  */
#define REC_PAUSE_WINDOW 300   /* ... within 5 min without a healthy stretch -> pause reboots   */
#define REC_PAUSE_S      120   /* for 2 min: keep a DSP session running (AA audio / nav voice)  */
#define REC_HEALTHY_S    30    /* healthy seconds in a row that end a series                    */
typedef struct { long last, last_reboot; int n; int nreb; long reb_first, paused_until; } rec_state;   /* CLOCK_MONOTONIC s */
enum { REC_NEW_SESSION = 0, REC_REBOOT = 1, REC_PAUSED = 2 };

/* v4.5.1 wedge second: >= 5 frames sent and at most a quarter of them shown (ported from v4.4B).
 * v4.5 paces a DSP that shows nothing to ~6.7 fps (one frame per 150 ms hold), so the old rule
 * "sent >= 8 && shown <= 2" could never fire: a DSP showing 1-2 fps (the v4.2 slow state) was seen
 * by neither STALL nor WEDGED. 3 such seconds in a row = wedge (live.inc). */
static int rec_wedge_second(unsigned long sent, unsigned long shown)
{
    return sent >= 5 && shown * 4 <= sent;
}
/* healthy second: the DSP shows >= 3/4 of what is sent and has no backlog; < 5 sent = no verdict */
static int rec_healthy_second(unsigned long sent, unsigned long shown, unsigned dspq)
{
    if (sent < 5) return -1;
    return shown * 4 >= sent * 3 && dspq <= 12;
}
/* REC_HEALTHY_S healthy seconds in a row: the DSP works -> forget the series and any pause */
static void rec_healthy(rec_state *st)
{
    st->n = 0; st->nreb = 0; st->reb_first = 0; st->paused_until = 0;
}
/* recovery paused (stalls of kind 1/3 are only logged, the session keeps running) */
static int rec_paused(const rec_state *st, long now)
{
    return st->paused_until != 0 && now < st->paused_until;
}
/* a new cicaalive run (AA start / display restart) retries at once */
static void rec_new_run(rec_state *st)
{
    st->nreb = 0; st->reb_first = 0; st->paused_until = 0;
}

/* One stall at time now (s). Updates st; returns the action and the time to wait before it (ms)
 * in *wait_ms.
 *  - stall kinds 1-3 (may_reboot = 1): a DSP reboot. A plain new DSP session never revived
 *    a genuine stall in any car log (v4.3: 0 of 3, 56.96/64.93 s; v4.2 after 204.8 s), a reboot
 *    did 3 of 4 times. If the previous reboot is less than REC_REBOOT_GAP_S ago, the wait is
 *    stretched until it is allowed (never a new session instead).
 *    v4.5.1: after REC_PAUSE_AFTER reboots within REC_PAUSE_WINDOW without a healthy stretch ->
 *    REC_PAUSED: no reboot, open a session and keep it running for REC_PAUSE_S (audio goes on),
 *    then retry (series of reboots counted from 0 again).
 *  - kind 4, DSP stream error (may_reboot = 0) and stalls while paused: new session, no reboot.
 * Backoff for a series of stalls < REC_WINDOW_S apart: 0, 2, 5, 10, 10 ... s. */
static int rec_decide(rec_state *st, long now, int may_reboot, unsigned *wait_ms)
{
    static const unsigned kWait[] = { 0, 2000, 5000, 10000 };
    long t; int act;
    if (st->paused_until && now >= st->paused_until) { st->paused_until = 0; st->nreb = 0; st->reb_first = 0; }
    if (st->last == 0 || now - st->last > REC_WINDOW_S) st->n = 0;   /* now < last: inside a wait */
    *wait_ms = kWait[st->n < 3 ? st->n : 3];
    if (rec_paused(st, now)) may_reboot = 0;         /* e.g. buffer timeout while paused */
    else if (may_reboot) {
        if (st->nreb == 0 || now - st->reb_first > REC_PAUSE_WINDOW) { st->nreb = 0; st->reb_first = now; }
        if (st->nreb >= REC_PAUSE_AFTER) {
            st->paused_until = now + REC_PAUSE_S; may_reboot = 0; *wait_ms = 0;
            st->last = now; if (st->n < 1000) st->n++;
            return REC_PAUSED;
        }
    }
    t = now + (long)(*wait_ms / 1000u);                /* when the recovery really runs */
    if (may_reboot && st->last_reboot != 0 && t - st->last_reboot < REC_REBOOT_GAP_S) {
        t = st->last_reboot + REC_REBOOT_GAP_S;        /* wait for the reboot gap instead */
        *wait_ms = (unsigned)(t - now) * 1000u;
    }
    if (*wait_ms > REC_WAIT_MAX_MS) *wait_ms = REC_WAIT_MAX_MS;   /* gap stretch <= 10 s anyway (last_reboot <= now) */
    if (may_reboot) { st->last_reboot = now + (long)(*wait_ms / 1000u); st->nreb++; }
    st->last = now + (long)(*wait_ms / 1000u);
    if (st->n < 1000) st->n++;
    act = may_reboot ? REC_REBOOT : REC_NEW_SESSION;
    return act;
}
#endif
