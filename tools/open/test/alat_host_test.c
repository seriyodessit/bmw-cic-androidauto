/* v4.6.1 host test for src/cicaalive/alat.h (media audio latency policy).
 * 1. unit checks: alat.txt parsing, record walk across the ring wrap, start drop, window trim,
 *    hole adaptation, "off" = v4.6;
 * 2. a model of the cicaalive AAC feeder (live.inc: alead pacing, floor wait, prime, silence)
 *    fed by a phone that sends 1367-byte records at real-time pace (car logs 20261130b), with
 *    jitter/bursts/clock drift; prints the ring backlog and checks the latency bound.
 * Build: gcc -std=c99 -Wall -Wextra -Werror -I src/cicaalive tools/open/test/alat_host_test.c */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "alat.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define RSZ 4096u              /* small ring so the tests cross the wrap */
static uint8_t ring[RSZ];
static uint32_t wpos, rpos;
static void put_rec(uint32_t len)
{
    uint32_t i;
    ring[wpos & (RSZ - 1)] = (uint8_t)len; ring[(wpos + 1) & (RSZ - 1)] = (uint8_t)(len >> 8);
    for (i = 0; i < len; i++) ring[(wpos + 2 + i) & (RSZ - 1)] = (uint8_t)i;
    wpos += len + 2;
}

static void unit(void)
{
    alat_cfg c; alat_win w; uint32_t i, n, d, a; uint64_t t;
    /* parsing */
    alat_parse(0, &c);
    CHECK(c.on && c.alead_us == 200000u && c.keep == 2 && c.over == 3 && c.prime == 2, "defaults");
    alat_parse("off\n", &c);
    CHECK(!c.on && c.alead_us == 300000u, "off");
    alat_parse("OFF", &c); CHECK(!c.on, "OFF");
    alat_parse("150", &c); CHECK(c.on && c.alead_us == 150000u && c.keep == 2, "alead only");
    alat_parse("300 64 200", &c); CHECK(c.alead_us == 300000u && c.keep == 4 && c.over == 10 && c.prime == 2, "3 numbers keep=%u over=%u", c.keep, c.over);
    alat_parse("600", &c); CHECK(c.alead_max_us == 600000u, "max follows a big alead");
    alat_parse("100", &c); CHECK(c.alead_max_us == 300000u, "max stays 300");
    alat_parse("5 9999 1", &c); CHECK(c.alead_us == 200000u && c.keep == 2 && c.over == 3, "out of range keeps defaults");
    alat_parse("200 0", &c); CHECK(c.keep == 0 && c.prime == 2, "keep 0");
    alat_parse("200 21", &c); CHECK(c.keep == 1 && c.prime == 1, "keep 1 -> prime 1");
    CHECK(alat_floor_us(&c, 200000u) == 80000u && alat_floor_us(&c, 100000u) == 50000u, "floor");
    alat_parse("off", &c); CHECK(alat_floor_us(&c, 40000u) == 80000u, "off floor = v4.6");

    /* record walk over the wrap (4096 B ring, 300-byte records) */
    wpos = rpos = RSZ - 500u;
    for (i = 0; i < 10; i++) put_rec(300);
    n = alat_count(ring, RSZ - 1u, rpos, wpos, 100);
    CHECK(n == 10, "count over wrap %u", n);
    CHECK(alat_count(ring, RSZ - 1u, rpos, wpos - 1u, 100) == 9, "incomplete last record not counted");
    CHECK(alat_count(ring, RSZ - 1u, rpos, wpos, 4) == 4, "count cap");
    a = alat_skip(ring, RSZ - 1u, rpos, wpos, 7);
    CHECK(a == rpos + 7u * 302u, "skip 7");
    CHECK(alat_skip(ring, RSZ - 1u, rpos, wpos, 50) == wpos, "skip stops at wpos");

    /* start drop */
    alat_defaults(&c);
    CHECK(alat_start_drop(&c, 60) == 58, "session-2 start: 60 queued -> 58 dropped");
    CHECK(alat_start_drop(&c, 2) == 0 && alat_start_drop(&c, 1) == 0, "no drop at keep");
    c.on = 0; CHECK(alat_start_drop(&c, 60) == 0, "off never drops"); c.on = 1;

    /* window: constant backlog 18 (v4.6 steady state) -> one trim to keep after 2 s */
    alat_win_reset(&w); d = 0;
    for (t = 0; t <= 2100000u; t += 2000u) d += alat_win_step(&w, &c, 18, t);
    CHECK(d == 16, "steady 18 -> drop 16 (got %u)", d);
    /* bursty arrivals: backlog 0..8 -> min 0 -> nothing */
    alat_win_reset(&w); d = 0;
    for (t = 0; t <= 10000000u; t += 2000u) d += alat_win_step(&w, &c, (uint32_t)((t / 21333u) % 9u), t);
    CHECK(d == 0, "jitter never trimmed (%u)", d);
    /* min 5 = keep + over: kept; 6: trimmed */
    alat_win_reset(&w); d = 0;
    for (t = 0; t <= 2100000u; t += 2000u) d += alat_win_step(&w, &c, 5, t);
    CHECK(d == 0, "5 AUs kept");
    alat_win_reset(&w); d = 0;
    for (t = 0; t <= 2100000u; t += 2000u) d += alat_win_step(&w, &c, 6, t);
    CHECK(d == 4, "6 AUs -> 4 dropped (%u)", d);

    /* holes */
    a = 200000u;
    a = alat_hole(&c, a, 150000u); CHECK(a == 240000u, "hole +40");
    for (i = 0; i < 20; i++) a = alat_hole(&c, a, 100000u);
    CHECK(a == 300000u, "hole cap 300 (%u)", a);
    CHECK(alat_hole(&c, 200000u, 2000000u) == 200000u, "pause is not a hole");
    c.on = 0; CHECK(alat_hole(&c, 300000u, 100000u) == 300000u, "off: no adaptation"); c.on = 1;
    CHECK(alat_relax(&c, 300000u, 59000000u) == 300000u, "relax waits 60 s");
    CHECK(alat_relax(&c, 300000u, 60000000u) == 280000u, "relax 20 ms");
    CHECK(alat_relax(&c, 210000u, 90000000u) == 200000u && alat_relax(&c, 200000u, 90000000u) == 200000u, "relax floor = configured");
}

/* ---- feeder model (1 ms steps). Returns mean/max arrival->play latency (ms) after warm-up. */
typedef struct { double avg_ms, max_ms; unsigned long holes, trims, dropped, sil; uint32_t alead_end, ring_end; } simres;
#define BIG (1u << 20)
static uint8_t *bring;
static uint32_t bw, br;
#define NARR (BIG / 1367u)
static uint64_t arr_t[NARR];   /* arrival time of record k (k % NARR) */
static simres sim(const alat_cfg *c0, uint32_t preload, uint32_t jitter /* max stall ms, 0 = none */, int drift_ppm, uint32_t secs)
{
    alat_cfg c = *c0; alat_win w; simres r; uint64_t now, apts = 0, clk = 0, next_ph = 0, hole_t = 0;
    uint32_t alead = c.on ? c.alead_us : ALAT_LEGACY_ALEAD, k_in = 0, k_out = 0, i, primed = 0, real = 0;
    double lsum = 0; unsigned long ln = 0; uint32_t burst_hold = 0;
    memset(&r, 0, sizeof r); alat_win_reset(&w); bw = br = 0;
    srand(7);
    for (i = 0; i < preload; i++) { bring[bw & (BIG - 1)] = 0x55; bring[(bw + 1) & (BIG - 1)] = 0x05; bw += 1367; arr_t[k_in++ % NARR] = 0; }
    for (now = 0; now < (uint64_t)secs * 1000000u; now += 1000u) {
        /* phone: one AU per 21333 us of ITS clock (drift_ppm < 0 = phone faster, as in the car logs);
           jitter = a USB stall of 40..jitter ms about every 3 s, then a burst */
        uint64_t per = 21333u + (uint64_t)((int64_t)21333 * drift_ppm / 1000000);
        if (jitter && !burst_hold && rand() % 3000 == 0) burst_hold = 40u + (uint32_t)(rand() % (jitter > 40u ? jitter - 39u : 1u));
        if (burst_hold) burst_hold--;
        while (!burst_hold && next_ph <= now) {
            bring[bw & (BIG - 1)] = 0x55; bring[(bw + 1) & (BIG - 1)] = 0x05; bw += 1367; arr_t[k_in++ % NARR] = now; next_ph += per;
        }
        if (now < 300000u) continue;                       /* DSP session comes up after 0.3 s */
        if (!clk) { clk = now; apts = alead; }             /* prefill alead of silence */
        if (c.on && primed) {
            uint32_t n = alat_count(bring, BIG - 1u, br, bw, 4096), dr = alat_win_step(&w, &c, n, now);
            if (dr) { br = alat_skip(bring, BIG - 1u, br, bw, dr); k_out += dr; r.trims++; r.dropped += dr; }
        }
        while (apts < (now - clk) + alead) {
            uint32_t n = alat_count(bring, BIG - 1u, br, bw, 4096);
            int have;
            if (!primed) {
                if (c.on ? n >= c.prime : (bw - br) >= 24000u) {
                    if (c.on) { uint32_t dr = alat_start_drop(&c, n); br = alat_skip(bring, BIG - 1u, br, bw, dr); k_out += dr; r.dropped += dr; if (dr) r.trims++; }
                    primed = 1; alat_win_reset(&w); n = alat_count(bring, BIG - 1u, br, bw, 4096);
                }
            }
            have = primed && n > 0;
            if (real && !have && apts > (now - clk) + alat_floor_us(&c, alead)) break;
            if (have) {
                double lat = (double)((clk + apts) - arr_t[k_out % NARR]) / 1000.0;   /* played at clk + its PTS */
                if (now > 5000000u) { lsum += lat; ln++; if (lat > r.max_ms) r.max_ms = lat; }
                br += 1367; k_out++; real++;
                if (hole_t) { uint32_t us = (uint32_t)(now - hole_t); uint32_t o = alead; hole_t = 0;
                    if (c.on && us <= ALAT_HOLE_MAX_US) { r.holes++; alead = alat_hole(&c, alead, us); (void)o; } }
            } else {
                r.sil++; if (real && c.on && !hole_t) hole_t = now ? now : 1;
                if (!c.on && primed && n == 0) primed = 0;   /* aac_take underrun re-primes only in v4.6 */
            }
            apts += ALAT_AU_US;
        }
    }
    r.avg_ms = ln ? lsum / (double)ln : 0; r.alead_end = alead / 1000u; r.ring_end = alat_count(bring, BIG - 1u, br, bw, 4096);
    return r;
}

int main(void)
{
    alat_cfg on, off; simres a, b;
    unit();
    bring = malloc(BIG); if (!bring) return 2;
    alat_defaults(&on); alat_parse("off", &off);
    /* session 1 of 20261130b: nothing queued at the start */
    a = sim(&off, 0, 0, 0, 60); b = sim(&on, 0, 0, 0, 60);
    printf("clean start      v4.6: avg %.0f max %.0f ms ring %u | v4.6.1: avg %.0f max %.0f ms ring %u holes %lu trims %lu\n",
           a.avg_ms, a.max_ms, a.ring_end, b.avg_ms, b.max_ms, b.ring_end, b.holes, b.trims);
    CHECK(a.avg_ms > 600 && a.avg_ms < 750, "v4.6 model ~0.67 s (ring 0.37 + alead 0.3): %.0f", a.avg_ms);
    CHECK(b.avg_ms < 260, "v4.6.1 clean start < 260 ms: %.0f", b.avg_ms);
    /* session 2: the phone streamed 1.3 s before the DSP session (60 AUs queued) */
    a = sim(&off, 60, 0, 0, 60); b = sim(&on, 60, 0, 0, 60);
    printf("1.3 s preloaded  v4.6: avg %.0f max %.0f ms ring %u | v4.6.1: avg %.0f max %.0f ms ring %u dropped %lu\n",
           a.avg_ms, a.max_ms, a.ring_end, b.avg_ms, b.max_ms, b.ring_end, b.dropped);
    CHECK(a.avg_ms > 1400, "v4.6 model keeps the preload: %.0f", a.avg_ms);
    CHECK(b.avg_ms < 260 && b.dropped >= 58, "v4.6.1 drops the preload: %.0f ms, %lu dropped", b.avg_ms, b.dropped);
    /* USB stalls 40-100 ms + bursts, phone clock 300 ppm fast (backlog creep as in the car), 10 min */
    a = sim(&off, 0, 100, -300, 600); b = sim(&on, 0, 100, -300, 600);
    printf("stalls<=100 ms, phone +300 ppm  v4.6: avg %.0f max %.0f ms ring %u | v4.6.1: avg %.0f max %.0f ms ring %u holes %lu trims %lu dropped %lu alead %u\n",
           a.avg_ms, a.max_ms, a.ring_end, b.avg_ms, b.max_ms, b.ring_end, b.holes, b.trims, b.dropped, b.alead_end);
    CHECK(a.max_ms > 800, "v4.6 creeps up: max %.0f", a.max_ms);
    CHECK(b.max_ms < 340 && b.avg_ms < 290, "v4.6.1 bounded (alead + keep..keep+over AUs): avg %.0f max %.0f", b.avg_ms, b.max_ms);
    CHECK(b.holes == 0 && b.trims >= 1, "stalls <= 100 ms covered by alead 200 - floor 80 (holes %lu), creep trimmed (%lu)", b.holes, b.trims);
    /* stalls up to 250 ms, phone 300 ppm slow: holes happen, alead adapts up to its cap, latency bounded */
    a = sim(&off, 0, 250, 300, 600); b = sim(&on, 0, 250, 300, 600);
    printf("stalls<=250 ms, phone -300 ppm  v4.6: avg %.0f max %.0f ms sil %lu | v4.6.1: avg %.0f max %.0f ms holes %lu trims %lu dropped %lu alead %u sil %lu\n",
           a.avg_ms, a.max_ms, a.sil, b.avg_ms, b.max_ms, b.holes, b.trims, b.dropped, b.alead_end, b.sil);
    CHECK(b.holes >= 1 && b.alead_end > 200 && b.alead_end <= 300, "alead adapts within its cap: %u", b.alead_end);
    CHECK(b.max_ms < 450, "v4.6.1 bounded with long stalls: max %.0f", b.max_ms);
    free(bring);
    if (g_fail) { printf("alat host test: %d FAILED\n", g_fail); return 1; }
    printf("alat host test OK\n");
    return 0;
}
