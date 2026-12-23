/* v4.6.8: planned DSP session change before the DSP's ~49700 frame limit (docs/V4.6.8-PTS.md).
 * Pure logic, host-tested (tools/open/test/sesslim_host_test.c).
 * Car logs 30.11-20.12: in 11 of 11 sessions that got that far the DSP left its normal video timing when
 * 49697..49725 frames had been sent (33 min at 25 fps); a new DSP session starts the count again. */
#ifndef AAP_SESSLIM_H
#define AAP_SESSLIM_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SL_HARD_FR 48500u   /* change now, whatever plays (~48 s before the limit at 25 fps, 40 s at 30) */
#define SL_HARD_S  1940u    /* the same by time: also keeps every us/ms/45 kHz value far from its 32-bit wrap */
#define SL_SOFT_FR 36000u   /* from here on: change as soon as nothing is heard (no stream, or digital silence) */
#define SL_SOFT_S  1440u

#define SL_SIL_AUS 23u      /* silent AAC units in a row = 0.49 s */
#define SL_TEST_MAX 20u     /* a test period ends after this many changes */

typedef struct { int on; uint32_t hard_s; unsigned done; } sl_cfg;

/* vsess.txt (parked tests only, used for one player run): "off" | "N" = change every N s (30..1940) */
static void sl_parse(const char *s, sl_cfg *c)
{
    unsigned v;
    c->on = 1; c->hard_s = SL_HARD_S; c->done = 0;
    if (!s) return;
    if (!strncmp(s, "off", 3)) c->on = 0;
    else if (sscanf(s, "%u", &v) == 1 && v >= 30 && v <= SL_HARD_S) c->hard_s = v;
}
/* count a planned change; a forgotten test period ends here */
static void sl_done(sl_cfg *c) { if (++c->done >= SL_TEST_MAX) c->hard_s = SL_HARD_S; }
/* 0 = go on, 1 = change now (nothing is heard), 2 = change now (limit close) */
static int sl_due(const sl_cfg *c, unsigned long frames, uint64_t sess_us, int audio)
{
    if (!c->on) return 0;
    if (frames >= SL_HARD_FR || sess_us >= (uint64_t)c->hard_s * 1000000u) return 2;
    return !audio && (frames >= SL_SOFT_FR || sess_us >= (uint64_t)SL_SOFT_S * 1000000u);
}

/* 1 = this AAC-LC stereo unit codes pure digital silence: both channels use the zero codebook for every band.
 * Only header bits are read (< 100 for silence, music stops at the first band). Anything unusual = 0. */
typedef struct { const uint8_t *p; uint32_t pos, end; } sl_bits;
static uint32_t sl_get(sl_bits *b, unsigned n)
{
    uint32_t v = 0;
    while (n--) { v <<= 1; if (b->pos < b->end) v |= (b->p[b->pos >> 3] >> (7u - (b->pos & 7u))) & 1u; b->pos++; }
    return v;
}
static int sl_silent(const uint8_t *au, uint32_t len)
{
    sl_bits b; uint32_t sfb, max, n, k; int ch;
    b.p = au; b.pos = 0; b.end = len * 8u;
    if (sl_get(&b, 3) != 1u) return 0;                      /* channel pair element */
    sl_get(&b, 4);
    if (!sl_get(&b, 1) || sl_get(&b, 1)) return 0;          /* common window, reserved bit 0 */
    if (sl_get(&b, 2) == 2u) return 0;                      /* 8 short blocks: transients */
    sl_get(&b, 1); max = sl_get(&b, 6);
    if (sl_get(&b, 1) || sl_get(&b, 2) == 1u) return 0;     /* no prediction, no per-band M/S mask */
    for (ch = 0; ch < 2; ch++) {
        sl_get(&b, 8);                                      /* global gain */
        for (sfb = 0; sfb < max; sfb += n) {
            if (sl_get(&b, 4)) return 0;                    /* a band with a signal */
            n = 0; do { k = sl_get(&b, 5); n += k; } while (k == 31u);
            if (!n) return 0;
        }
        if (sl_get(&b, 3)) return 0;                        /* pulse, TNS, gain control */
    }
    return b.pos <= b.end;
}
#endif
