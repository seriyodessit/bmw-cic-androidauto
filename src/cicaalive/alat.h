/* v4.6.1 audio latency policy for the AAC media ring (ring channel 0 -> DSP M4AC).
 * Pure functions, no I/O: tools/open/test/alat_host_test.c checks them on the host.
 *
 * Why (car logs 20261130a/b, cicaalive STAT aw=/real=, every phone AU = 1365 B + 2 B header):
 *  - v4.6 started real audio only when 24000 B (~17.5 AUs = 373 ms) were in the ring and never
 *    took the ring below that again (the phone sends at real-time pace, the DSP feeder takes at
 *    real-time pace): ring backlog 17-19 AUs = 0.36-0.40 s for the whole session.
 *  - a DSP session that starts while the phone already streams (2nd and later sessions) found
 *    ~1.3 s in the ring and kept 40-47 AUs = 0.86-1.01 s for 7 minutes; only > 98304 B (1.5 s)
 *    was ever cut. The backlog also creeps up ~1 AU/min (phone clock vs DSP clock).
 *  - on top of that, alead = 300 ms of audio is kept queued in the DSP ahead of the clock we
 *    assume, and the DSP's own "Clk Start" came ~0.3 s after that assumed clock (dspdbg 60,
 *    20261130b sessions 2 and 3: 314 / 287 ms, +-50 ms logger granularity).
 * Policy (alat.txt, default on):
 *  - start real audio after `prime` AUs; whatever is older than the newest `keep` AUs at that
 *    moment is dropped (AU boundaries, AAC-LC AUs decode independently);
 *  - continuous: the smallest backlog seen in each `win_us` window is a backlog nobody needs;
 *    if it is above keep + over, the oldest (min - keep) AUs are dropped at once;
 *  - alead default 200 ms (was 300); a "hole" (a silent AU sent while real audio was flowing,
 *    the phone's data came too late) raises alead by 40 ms up to alead_max (300 ms = v4.6),
 *    60 s without a hole take 20 ms back;
 *  - an underrun inside a stream does not re-prime: the late AUs refill the DSP lead.
 * "off" = exactly the v4.6 behaviour (prime 24000 B, cap 98304 B, alead 300 ms, no trim). */
#ifndef AAP_ALAT_H
#define AAP_ALAT_H
#include <stdint.h>

#define ALAT_AU_US        21333u     /* one AAC-LC AU = 1024 samples @ 48 kHz */
#define ALAT_LEGACY_ALEAD 300000u
#define ALAT_HOLE_STEP    40000u
#define ALAT_HOLE_MAX_US  1000000u   /* a longer gap is a pause of the phone, not jitter */

typedef struct {
    int on;                  /* 0 = v4.6 behaviour */
    uint32_t alead_us;       /* audio lead ahead of the assumed DSP clock (start value) */
    uint32_t alead_max_us;   /* ceiling of the hole adaptation */
    uint32_t keep;           /* AUs kept in the ring at start / after a trim */
    uint32_t over;           /* trim when the window minimum is > keep + over AUs */
    uint32_t win_us;         /* minimum window */
    uint32_t prime;          /* AUs needed before real audio starts */
} alat_cfg;

static void alat_defaults(alat_cfg *c)
{
    c->on = 1; c->alead_us = 200000u; c->alead_max_us = 300000u;   /* max = the v4.6 lead */
    c->keep = 2; c->over = 3; c->win_us = 2000000u; c->prime = 2;
}
static uint32_t alat_ms_to_au(uint32_t ms) { return (ms * 1000u + ALAT_AU_US - 1u) / ALAT_AU_US; }

/* alat.txt: "off" | "alead_ms [keep_ms [over_ms]]". Out-of-range numbers keep the default.
 * Returns 1 if the text changed anything. */
static int alat_parse(const char *s, alat_cfg *c)
{
    uint32_t v[3]; int k = 0, chg = 0;
    alat_defaults(c);
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    if ((s[0] == 'o' || s[0] == 'O') && (s[1] == 'f' || s[1] == 'F')) {
        c->on = 0; c->alead_us = ALAT_LEGACY_ALEAD; c->alead_max_us = ALAT_LEGACY_ALEAD; return 1;
    }
    while (*s && k < 3) {
        if (*s < '0' || *s > '9') { if (*s == '\n') break; s++; continue; }
        v[k] = 0;
        while (*s >= '0' && *s <= '9') { if (v[k] < 100000u) v[k] = v[k] * 10u + (uint32_t)(*s - '0'); s++; }
        k++;
    }
    if (k >= 1 && v[0] >= 20 && v[0] <= 1000) { c->alead_us = v[0] * 1000u; chg = 1;
        if (c->alead_max_us < c->alead_us) c->alead_max_us = c->alead_us; }
    if (k >= 2 && v[1] <= 500) { c->keep = alat_ms_to_au(v[1]); if (c->prime > c->keep && c->keep) c->prime = c->keep; chg = 1; }
    if (k >= 3 && v[2] >= 20 && v[2] <= 2000) { c->over = alat_ms_to_au(v[2]); chg = 1; }
    if (!c->prime) c->prime = 1;
    return chg;
}

/* the feeder waits for a late AU while the DSP still has more than this queued (est.) */
static uint32_t alat_floor_us(const alat_cfg *c, uint32_t alead_us)
{
    if (!c->on) return 80000u;
    return alead_us / 2u < 80000u ? alead_us / 2u : 80000u;
}

/* ring records [u16 LE len][AU]; d = ring data, mask = size - 1 */
static uint32_t alat_u16(const uint8_t *d, uint32_t mask, uint32_t pos)
{
    return (uint32_t)d[pos & mask] | (uint32_t)d[(pos + 1u) & mask] << 8;
}
/* number of COMPLETE records between rpos and wpos (at most max) */
static uint32_t alat_count(const uint8_t *d, uint32_t mask, uint32_t rpos, uint32_t wpos, uint32_t max)
{
    uint32_t n = 0;
    while (n < max) {
        uint32_t avail = wpos - rpos, len;
        if (avail < 2u) break;
        len = alat_u16(d, mask, rpos);
        if (len + 2u > avail) break;
        rpos += len + 2u; n++;
    }
    return n;
}
/* rpos after skipping n complete records (stops early at an incomplete one) */
static uint32_t alat_skip(const uint8_t *d, uint32_t mask, uint32_t rpos, uint32_t wpos, uint32_t n)
{
    while (n--) {
        uint32_t avail = wpos - rpos, len;
        if (avail < 2u) break;
        len = alat_u16(d, mask, rpos);
        if (len + 2u > avail) break;
        rpos += len + 2u;
    }
    return rpos;
}
/* AUs to drop when real audio starts with n AUs in the ring */
static uint32_t alat_start_drop(const alat_cfg *c, uint32_t n)
{
    return (c->on && n > c->keep) ? n - c->keep : 0u;
}

typedef struct { uint32_t wmin; uint64_t t0; int have; } alat_win;
static void alat_win_reset(alat_win *w) { w->have = 0; w->wmin = 0; w->t0 = 0; }
/* one backlog sample (AUs waiting in the ring right after the feeder ran). Returns the number
 * of oldest AUs to drop now (0 = none); a drop starts a new window. */
static uint32_t alat_win_step(alat_win *w, const alat_cfg *c, uint32_t nrec, uint64_t now_us)
{
    uint32_t m;
    if (!w->have) { w->have = 1; w->t0 = now_us; w->wmin = nrec; return 0; }
    if (nrec < w->wmin) w->wmin = nrec;
    if (now_us - w->t0 < c->win_us) return 0;
    m = w->wmin; w->have = 0;
    if (!c->on || m <= c->keep + c->over) return 0;
    return m - c->keep;
}
/* no hole for quiet_us: step an adapted alead back towards the configured one (20 ms per 60 s) */
#define ALAT_RELAX_US   60000000u
#define ALAT_RELAX_STEP 20000u
static uint32_t alat_relax(const alat_cfg *c, uint32_t alead_us, uint64_t quiet_us)
{
    if (!c->on || quiet_us < ALAT_RELAX_US || alead_us <= c->alead_us) return alead_us;
    return alead_us - ALAT_RELAX_STEP < c->alead_us ? c->alead_us : alead_us - ALAT_RELAX_STEP;
}
/* a silent AU went out while real audio was flowing and real audio came back after hole_us:
 * new alead */
static uint32_t alat_hole(const alat_cfg *c, uint32_t alead_us, uint32_t hole_us)
{
    if (!c->on || hole_us > ALAT_HOLE_MAX_US) return alead_us;
    alead_us += ALAT_HOLE_STEP;
    return alead_us > c->alead_max_us ? c->alead_max_us : alead_us;
}
#endif
