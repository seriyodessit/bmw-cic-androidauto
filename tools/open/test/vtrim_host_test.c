/* v4.6.1 host test: video PTS trim controller (src/cicaalive/vtrim.h). */
#include <stdio.h>
#include <stdlib.h>
#include "vtrim.h"
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); fails++; } else printf("ok   %s\n", m); } while (0)
int main(void)
{
    vtrim_t v; int i, r; uint32_t t = 0, last = 0, p; int have = 0;
    /* off */
    vt_reset(&v, 0, VT_MARGIN_DEF);
    CHECK(vt_second(&v, 330000, 25, 1) == 0 && vt_frame(&v) == 0, "off: never trims");
    /* calibration needs VT_CAL_S healthy seconds in a row */
    vt_reset(&v, 1, VT_MARGIN_DEF);
    vt_second(&v, 330000, 25, 1); vt_second(&v, 330000, 25, 0);
    CHECK(v.phase == VT_CAL && v.ncal == 0, "unhealthy second restarts calibration");
    CHECK(vt_second(&v, 330000, 3, 1) == 0 && v.ncal == 0, "< 5 shown = no verdict");
    vt_second(&v, 340000, 25, 1); vt_second(&v, 310000, 25, 1); r = vt_second(&v, 330000, 25, 1);
    CHECK(r == 1 && v.phase == VT_RUN && v.base_us == 330000 && v.target_us == 270000, "baseline = median, target = base - 60 ms");
    CHECK(vt_frame(&v) == VT_STEP_US, "trim ramps by one step per frame");
    for (i = 0; i < 400; i++) t = vt_frame(&v);
    CHECK(t == 270000, "trim reaches target and stays");
    /* on-time seconds do not change anything */
    CHECK(vt_second(&v, 335000, 25, 1) == 0 && v.trim_us == 270000, "delay within base+30 ms: keep");
    /* late -> back off at once */
    r = vt_second(&v, 380000, 25, 1);
    CHECK(r == 2 && v.trim_us == 210000 && v.target_us == 210000 && vt_frame(&v) == 210000, "late second backs off 60 ms, target follows");
    for (i = 0; i < 10; i++) r = vt_second(&v, 380000, 25, i & 1);
    CHECK(v.trim_us == 0 && vt_frame(&v) == 0 && v.lates <= VT_MAX_LATES, "repeated late seconds -> trim back to 0, then no more lates counted");
    vt_reset(&v, 1, 20000); for (i = 0; i < 3; i++) vt_second(&v, 1200000, 25, 1); for (i = 0; i < 500; i++) vt_frame(&v);
    for (i = 0; i < VT_MAX_LATES; i++) vt_second(&v, 1300000, 25, 1);
    CHECK(v.phase == VT_DISABLED && vt_frame(&v) == 0, "VT_MAX_LATES late seconds -> trim off for the session");
    /* implausible baselines */
    vt_reset(&v, 1, VT_MARGIN_DEF);
    vt_second(&v, 2000000, 25, 1);
    CHECK(v.ncal == 0, "baseline > 1.5 s ignored");
    vt_reset(&v, 1, VT_MARGIN_DEF);
    for (i = 0; i < 3; i++) vt_second(&v, 40000, 25, 1);
    CHECK(v.phase == VT_RUN && v.target_us == 0, "base below margin -> target 0");
    vt_reset(&v, 1, 20000);
    for (i = 0; i < 3; i++) vt_second(&v, 1200000, 25, 1);
    CHECK(v.target_us == VT_MAX_US, "target capped at VT_MAX_US");
    /* PTS: never negative, strictly increasing, trim never pushes below previous */
    p = vt_pts(30000, 50000, 0, 0); CHECK(p == 0, "negative PTS clamped to 0");
    last = 100000; have = 1;
    p = vt_pts(100000, 0, last, have); CHECK(p == 101000, "equal PTS bumped +1 ms");
    p = vt_pts(140000, 60000, last, have); CHECK(p == 101000, "trim jump never goes backwards");
    p = vt_pts(200000, 4000, last, have); CHECK(p == 196000, "normal trimmed PTS");
    /* back-off makes PTS jump forward only */
    p = vt_pts(240000, 0, 196000, 1); CHECK(p == 240000, "back-off = forward jump");
    /* review rc2: 32-bit PTS wrap (71.6 min) passes through like rc3, no 1 ms crawl */
    p = vt_pts(4000, 0, 4294950000u, 1); CHECK(p == 4000, "PTS wrap: small PTS after 2^32-17 ms accepted");
    p = vt_pts(20000, 200000, 4294950000u, 1); CHECK(p == 0, "PTS wrap with trim: clamped to 0, still after");
    p = vt_pts(4294900000LL, 0, 4294950000u, 1); CHECK(p == 4294951000u, "near wrap: older PTS still bumped +1 ms");
    p = vt_pts(5000, 0, 4294967000u, 1); CHECK(p == 5000, "wrap right at 2^32");
    if (fails) { printf("VTRIM: %d FAIL\n", fails); return 1; }
    printf("VTRIM: ALL OK\n"); return 0;
}
