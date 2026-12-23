/* v4.6.1: video PTS trim (closed loop) - pure logic, no I/O, host-tested (tools/open/test/vtrim_host_test.c).
 *
 * Evidence (docs/V4.6.1.md): in healthy E61 sessions the DSP holds frames until its clock reaches their
 * PTS (dspdbg 30 diagnostic log, 31 sessions: only 6 "Show Vid Late" lines in hours of video), and the
 * measured delay (our clock - PTS of the frame on screen, DSP time message 0xe7/1) is a constant ~300-345 ms.
 * So every frame waits ~delay ms in the DSP for its PTS. Lowering the PTS by `trim` shows it `trim` ms
 * earlier, as long as the frame is still decoded in time. The DSP has its own ~6 frame pipeline (stall log
 * 30.11: late frames, dspq stuck at 6), so trimming too far makes frames late; then the measured delay
 * rises above the baseline (it is independent of the trim while frames are on time). That is the feedback:
 *   calibrate: baseline B = median of VT_CAL_S healthy seconds' mean delay, trim 0;
 *   run:       target = B - margin (clamped 0..VT_MAX_US), approached by <= VT_STEP_US per frame;
 *   late:      a second whose mean delay > B + VT_LATE_US -> trim and target drop by VT_BACK_US at once
 *              (PTS jump forward = never "into the past"); VT_MAX_LATES of them -> trim off for the session.
 * The trim only ever lowers PTS relative to arrival + vlead; the caller keeps PTS strictly increasing. */
#ifndef AAP_VTRIM_H
#define AAP_VTRIM_H
#include <stdint.h>

#define VT_CAL_S      3          /* healthy seconds for the baseline */
#define VT_MAX_US     400000u    /* never trim more than this */
#define VT_STEP_US    1000u      /* per sent frame (~25 ms/s at 25 fps): slow, so a late second overshoots little */
#define VT_LATE_US    30000      /* mean delay this far above the baseline = frames late */
#define VT_BACK_US    60000u     /* back-off per late second */
#define VT_MAX_LATES  6
#define VT_MARGIN_DEF 60000u     /* default margin (vtrim.txt "N" ms, 20..1000; "off") */
enum { VT_OFF = 0, VT_CAL = 1, VT_RUN = 2, VT_DISABLED = 3 };

typedef struct {
    int phase, lates, ncal;
    uint32_t margin_us, target_us, trim_us;
    int32_t base_us, cal[VT_CAL_S];
} vtrim_t;

static void vt_reset(vtrim_t *v, int on, uint32_t margin_us)
{
    int i;
    v->phase = on ? VT_CAL : VT_OFF; v->lates = 0; v->ncal = 0;
    v->margin_us = margin_us; v->target_us = 0; v->trim_us = 0; v->base_us = 0;
    for (i = 0; i < VT_CAL_S; i++) v->cal[i] = 0;
}
/* one second of measurements: mean delay (us) of the frames shown in it, nshown = how many,
 * healthy = flow is normal (enough frames sent, DSP shows them, no backlog). Returns 1 if the
 * phase or target changed (worth a log line), 2 on a late second (back-off). */
static int vt_second(vtrim_t *v, int32_t mean_us, unsigned nshown, int healthy)
{
    if (v->phase == VT_OFF || v->phase == VT_DISABLED) return 0;
    if (nshown < 5) return 0;                                   /* no verdict */
    if (v->phase == VT_CAL) {
        int i, j; int32_t s[VT_CAL_S], t, b;
        if (!healthy || mean_us < 20000 || mean_us > 1500000) { v->ncal = 0; return 0; }   /* must be in a row */
        v->cal[v->ncal++] = mean_us;
        if (v->ncal < VT_CAL_S) return 0;
        for (i = 0; i < VT_CAL_S; i++) s[i] = v->cal[i];
        for (i = 0; i < VT_CAL_S; i++) for (j = i + 1; j < VT_CAL_S; j++) if (s[j] < s[i]) { t = s[i]; s[i] = s[j]; s[j] = t; }
        v->base_us = b = s[VT_CAL_S / 2];
        if (b > (int32_t)v->margin_us) v->target_us = (uint32_t)(b - (int32_t)v->margin_us);
        else v->target_us = 0;
        if (v->target_us > VT_MAX_US) v->target_us = VT_MAX_US;
        v->phase = VT_RUN;
        return 1;
    }
    /* VT_RUN */
    if (mean_us > v->base_us + VT_LATE_US && v->trim_us > 0) {
        v->trim_us = v->trim_us > VT_BACK_US ? v->trim_us - VT_BACK_US : 0;
        v->target_us = v->trim_us;
        if (++v->lates >= VT_MAX_LATES) { v->phase = VT_DISABLED; v->trim_us = v->target_us = 0; }
        return 2;
    }
    return 0;
}
/* per sent frame: current trim (us), moved towards the target by at most VT_STEP_US */
static uint32_t vt_frame(vtrim_t *v)
{
    if (v->phase != VT_RUN) return v->trim_us = 0;
    if (v->trim_us + VT_STEP_US <= v->target_us) v->trim_us += VT_STEP_US;
    else if (v->trim_us < v->target_us) v->trim_us = v->target_us;
    else if (v->trim_us > v->target_us) v->trim_us = v->target_us;   /* only after a back-off (already equal) */
    return v->trim_us;
}
/* PTS (us) of a frame: arrival-based value minus trim, strictly above the previous one (+1 ms),
 * never below 0. last_us = previous frame's PTS (0 = none yet).
 * Review rc2: the PTS is a 32-bit us value (prop 14) and wraps after 71.6 min of one DSP session, as in
 * rc3. rc1 compared as int64, so at the wrap every frame became last + 1 ms (PTS crawling 25 ms/s for up
 * to (trim + 40 ms) / 1 ms frames, i.e. ~12 s of late frames) before wrapping itself. Now "after" is the
 * serial-number comparison (int32 difference), so the wrap is passed through exactly like rc3. */
static uint32_t vt_pts(int64_t raw_us, uint32_t trim_us, uint32_t last_us, int have_last)
{
    int64_t p = raw_us - (int64_t)trim_us;
    uint32_t q;
    if (p < 0) p = 0;
    q = (uint32_t)p;
    if (have_last && (int32_t)(q - last_us) <= 0) q = last_us + 1000u;
    return q;
}
#endif
