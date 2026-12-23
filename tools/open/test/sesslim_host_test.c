/* v4.6.8 host test: planned DSP session change (sesslim.h) against the limits seen in the car logs and the
 * 32-bit wraps of the PTS chain. Same per-frame arithmetic as live.inc; "off" is the negative control. */
#include <stdio.h>
#include "sesslim.h"
#include "vtrim.h"
#include "aac_sil.h"
static int bad;
#define CHECK(c) do { if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* frames sent when the video timing broke, logs/20261222a (tools/dsp-re/onset.py) */
static const unsigned kOnset[] = { 49720, 49721, 49708, 49725, 49719, 49720, 49720, 49719, 49720, 49697, 49707 };
#define DSP_LIMIT 49697u        /* lowest of them */

typedef struct { unsigned sessions, over_dsp, over_x48, wrap_us, back; double gap_min_s; } res_t;
/* secs of driving at fps10/10; music != 0 = never a quiet moment, else quiet for the last 60 s of each 10 min */
static res_t drive(sl_cfg *c, unsigned secs, unsigned fps10, int music)
{
    res_t r = { 1, 0, 0, 0, 0, 1e9 }; uint64_t t, t0 = 0, step = 10000000u / fps10, end = (uint64_t)secs * 1000000u;
    unsigned long fr = 0; uint32_t last = 0; int have = 0;
    for (t = 0; t < end; t += step) {
        int audio = music || (t / 1000000u) % 600u < 540u;
        uint64_t p; uint32_t pts;
        if (sl_due(c, fr, t - t0, audio)) {
            if ((double)(t - t0) / 1e6 < r.gap_min_s) r.gap_min_s = (double)(t - t0) / 1e6;
            t0 = t; fr = 0; have = 0; r.sessions++; sl_done(c);
        }
        p = t - t0 + 50000u;
        pts = vt_pts((int64_t)p, 0, last, have);
        if (have && pts < last) r.back++;                         /* PTS jumped back inside one session */
        if (p >> 32) r.wrap_us++;                                 /* 71.6 min wrap of the us value */
        if ((p * 45u / 1000u * 48u) >> 32) r.over_x48++;          /* the 1988 s hypothesis */
        last = pts; have = 1;
        if (++fr >= DSP_LIMIT) r.over_dsp++;
    }
    return r;
}
int main(void)
{
    static const unsigned kFps10[] = { 10, 50, 150, 250, 300, 600 };
    sl_cfg def, off, t60; unsigned i, m; res_t r;
    sl_parse(0, &def); sl_parse("off\n", &off); sl_parse("60", &t60);
    CHECK(def.on && def.hard_s == SL_HARD_S);
    CHECK(!off.on && t60.on && t60.hard_s == 60);
    { static const char *kJunk[] = { "", "x", "5", "99999", "-1", "default", "pts 1900" };
      for (i = 0; i < sizeof kJunk / sizeof *kJunk; i++) { sl_cfg j; sl_parse(kJunk[i], &j); CHECK(j.on && j.hard_s == SL_HARD_S); } }
    for (i = 0; i < sizeof kOnset / sizeof *kOnset; i++) CHECK(kOnset[i] >= DSP_LIMIT && sl_due(&def, kOnset[i] - 1000u, 0, 1) == 2);
    CHECK(!sl_due(&def, SL_HARD_FR - 1, 0, 1) && sl_due(&def, SL_SOFT_FR, 0, 0) == 1 && !sl_due(&def, SL_SOFT_FR - 1, 0, 0));
    for (i = 0; i < sizeof kFps10 / sizeof *kFps10; i++) for (m = 0; m < 2; m++) {        /* 5 h drive */
        r = drive(&def, 5 * 3600, kFps10[i], (int)m);
        printf("5 h, %4.1f fps, %s: %u sessions, shortest %.0f s, past limit: dsp %u, x48 %u, us wrap %u, back %u\n", kFps10[i] / 10.0,
               m ? "music all the time" : "with pauses       ", r.sessions, r.gap_min_s, r.over_dsp, r.over_x48, r.wrap_us, r.back);
        CHECK(!r.over_dsp && !r.over_x48 && !r.wrap_us && !r.back);
        CHECK(r.gap_min_s > (kFps10[i] > 300 ? 590 : 1190));
    }
    r = drive(&off, 5 * 3600, 250, 1);                             /* negative control: the car's behaviour until now */
    printf("NEGATIVE CONTROL off: %u session, past limit: dsp %u, x48 %u, us wrap %u, back %u\n", r.sessions, r.over_dsp, r.over_x48, r.wrap_us, r.back);
    CHECK(r.sessions == 1 && r.over_dsp && r.over_x48 && r.wrap_us && r.back);
    r = drive(&t60, 600, 250, 1); CHECK(r.sessions == 10);
    r = drive(&t60, 5 * 3600, 250, 1); CHECK(t60.hard_s == SL_HARD_S && r.sessions < 24 && !r.over_dsp);   /* forgotten test ends by itself */
    {   /* stereo AAC-LC: encoder silence as at the start of 25 phone streams (21 11 45 00 / 21 21 45 00), our own silent AU, phone music */
        static const uint8_t kSil[] = { 0x21, 0x11, 0x45, 0x00, 0x14, 0x50, 0x01, 0x46, 0xf0, 0x81, 0x0a, 0x5a }, kSil1[] = { 0x21, 0x21, 0x45, 0x00, 0x14, 0x50, 0x01, 0x46, 0xf0, 0x81 },
            kMus[] = { 0x21, 0x1a, 0x94, 0xc5, 0xfc, 0xc2, 0x10, 0x10 }, kMus2[] = { 0x21, 0x1a, 0x94, 0xdd, 0xfd, 0x69, 0xbd, 0x1b };
        uint8_t x[sizeof kSil]; uint32_t bit;
        CHECK(sl_silent(kSil, sizeof kSil) && sl_silent(kSil1, sizeof kSil1) && sl_silent(aac_sil, sizeof aac_sil));
        CHECK(!sl_silent(kMus, sizeof kMus) && !sl_silent(kMus2, sizeof kMus2));
        for (i = 0; i < 8; i++) CHECK(!sl_silent(kSil, i));                            /* cut short: never silent */
        for (bit = 29; bit < 33; bit++) { memcpy(x, kSil, sizeof x); x[bit >> 3] ^= (uint8_t)(0x80 >> (bit & 7)); CHECK(!sl_silent(x, sizeof x)); }   /* left band has a codebook */
        for (bit = 49; bit < 53; bit++) { memcpy(x, kSil, sizeof x); x[bit >> 3] ^= (uint8_t)(0x80 >> (bit & 7)); CHECK(!sl_silent(x, sizeof x)); }   /* right band */
    }
    printf(bad ? "sesslim: %d FAILED\n" : "sesslim OK\n", bad);
    return bad != 0;
}
