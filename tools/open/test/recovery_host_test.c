/* v4.4A host test of src/cicaalive/recovery.h (cc -I src/cicaalive). Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdint.h>
#include "recovery.h"
static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); bad++; } } while (0)
int main(void)
{
    uint32_t t; rec_state st = {0, 0, 0, 0, 0, 0}; unsigned w; long now; int i, act, reboots, restarts; long last_reboot;
    /* 1. the v4.3 bug: the callback wrote g_shown_last_us 14 ms after the loop sampled now */
    t = 0x12345678u;
    CHECK(rec_age_us(t, t + 14000u) == 0, "negative age must be 0 (v4.3 printed 4294953 ms)");
    CHECK((uint32_t)(t - (t + 14000u)) / 1000u == 4294953u, "v4.3 arithmetic reproduces the car log value");
    CHECK(rec_age_us(t + 3100000u, t) == 3100000u, "plain age");
    CHECK(rec_age_us(5000u, 0xfffff000u) == 5000u + 0x1000u, "age across the 32-bit wrap");
    /* 2. back-to-back stalls (a stall ~4.3 s after every new session) for 10 minutes.
       v4.5.1: reboots (>= REC_REBOOT_GAP_S apart, waits <= 10 s) until REC_PAUSE_AFTER reboots
       within REC_PAUSE_WINDOW, then REC_PAUSED: one session kept running for REC_PAUSE_S (the
       stall detectors only log meanwhile), then reboots again. */
    now = 1000; restarts = reboots = 0; last_reboot = -1000; { int pauses = 0;
    for (i = 0; i < 1000 && now < 1000 + 600; i++) {
        act = rec_decide(&st, now, 1, &w);
        if (restarts == 0) CHECK(w == 0 && act == REC_REBOOT, "first stall: reboot at once");
        CHECK(w <= REC_WAIT_MAX_MS, "wait %u ms > cap", w);
        CHECK(act != REC_NEW_SESSION, "stall kinds 1-3 never get a plain session (outside a pause)");
        now += (long)(w / 1000u);
        if (act == REC_REBOOT) {
            CHECK(now - last_reboot >= REC_REBOOT_GAP_S, "reboots %ld s apart", now - last_reboot);
            last_reboot = now; reboots++; now += 2;
            now += 4;                             /* next session stalls after ~4.3 s */
        } else {
            pauses++;
            CHECK(rec_paused(&st, now) && rec_paused(&st, now + REC_PAUSE_S - 1) && !rec_paused(&st, now + REC_PAUSE_S),
                  "pause lasts REC_PAUSE_S");
            CHECK(reboots % REC_PAUSE_AFTER == 0, "pause after %d reboots", reboots);
            now += REC_PAUSE_S;                   /* session runs, stalls only logged */
        }
        restarts++;
    }
    printf("10 min of a DSP that never recovers: %d reboots, %d pauses of %d s (v4.3 rate: ~140 restarts)\n", reboots, pauses, REC_PAUSE_S);
    CHECK(pauses >= 2 && reboots <= 25, "reboots %d pauses %d", reboots, pauses); }
    /* 2b. a buffer timeout (kind 2) inside a pause: new session, no reboot */
    { rec_state p = {0, 0, 0, 0, 0, 0}; long t0 = 5000; int k;
      for (k = 0; k < REC_PAUSE_AFTER; k++) { CHECK(rec_decide(&p, t0, 1, &w) == REC_REBOOT, "reboot %d", k); t0 += 12; }
      CHECK(rec_decide(&p, t0, 1, &w) == REC_PAUSED, "6th stall within 5 min -> paused");
      CHECK(rec_decide(&p, t0 + 30, 1, &w) == REC_NEW_SESSION, "kind 2 while paused -> new session, no reboot");
      CHECK(rec_decide(&p, t0 + REC_PAUSE_S + 1, 1, &w) == REC_REBOOT, "after the pause: reboot again");
      /* healthy stretch ends a pause and the series */
      rec_decide(&p, t0 + 200, 1, &w); rec_decide(&p, t0 + 215, 1, &w); rec_decide(&p, t0 + 230, 1, &w); rec_decide(&p, t0 + 245, 1, &w);
      p.paused_until = t0 + 400; rec_healthy(&p);
      CHECK(!rec_paused(&p, t0 + 300) && p.nreb == 0 && p.n == 0, "healthy -> no pause, counters 0");
      p.nreb = 4; p.paused_until = t0 + 999; rec_new_run(&p);
      CHECK(p.nreb == 0 && !rec_paused(&p, t0 + 500), "new cicaalive run -> retry at once"); }
    /* 2c. wedge rule (v4.5.1 = v4.4B): v4.5 paces a non-showing DSP to ~6.7 fps */
    CHECK(rec_wedge_second(6, 1) && rec_wedge_second(7, 0) && rec_wedge_second(16, 1), "slow DSP at paced rate = wedge second");
    CHECK(!(6 >= 8 && 1 <= 2), "the v4.3 rule (sent >= 8 && shown <= 2) misses 6 sent / 1 shown");
    CHECK(!rec_wedge_second(25, 24) && !rec_wedge_second(4, 0) && !rec_wedge_second(13, 12) && !rec_wedge_second(8, 3),
          "healthy / sparse seconds are not wedge seconds");
    CHECK(rec_healthy_second(25, 24, 9) == 1 && rec_healthy_second(25, 24, 20) == 0 && rec_healthy_second(6, 1, 9) == 0 &&
          rec_healthy_second(3, 0, 5) == -1, "healthy second rule");
    /* 3. quiet for > 120 s -> new series, no wait */
    rec_healthy(&st);                             /* (or a pause would still be counting) */
    act = rec_decide(&st, now + 121, 1, &w);
    CHECK(w == 0 && act == REC_REBOOT, "new series: reboot at once (got %u, act %d)", w, act);
    CHECK(st.n == 1, "series counter restarts (n=%d)", st.n);
    /* 4. reboot gap not elapsed -> wait for it, never a plain session */
    { rec_state g = {0, 0, 0, 0, 0, 0};
      rec_decide(&g, 200, 1, &w);                 /* reboot at 200 */
      act = rec_decide(&g, 203, 1, &w);           /* stall 3 s later: backoff 2 s -> 205, gap -> 210 */
      CHECK(act == REC_REBOOT && w == 7000, "stall 3 s after a reboot waits 7 s then reboots (w=%u)", w); }
    /* 5. DSP stream errors never reboot */
    { rec_state e = {0, 0, 0, 0, 0, 0}; int k;
      for (k = 0; k < 5; k++) CHECK(rec_decide(&e, 500 + 100 * k, 0, &w) == REC_NEW_SESSION, "stream error -> new session"); }
    /* 6. backoff 0, 2, 5, 10, 10 s and the series survives a cicaalive restart inside a wait */
    { rec_state s2 = {0, 0, 0, 0, 0, 0}; unsigned exp[] = {0, 2000, 5000, 10000, 10000}; long tt[] = {100, 140, 180, 220, 221}; int k;
      for (k = 0; k < 5; k++) { rec_decide(&s2, tt[k], 0, &w); CHECK(w == exp[k], "backoff #%d = %u (want %u)", k, w, exp[k]); } }
    printf("RECOVERY HOST TEST %s\n", bad ? "BAD" : "OK");
    return bad != 0;
}
