/* hud_replay.py: libcicaa's nav code (aa_nav.h, aa_hud.h via aa_core.c) on the clock of a car log. */
#include <time.h>
static unsigned long long g_fake_us = 1000000000ULL;
static int fake_clock(struct timespec *t) { t->tv_sec = (time_t)(g_fake_us / 1000000ULL); t->tv_nsec = (long)(g_fake_us % 1000000ULL) * 1000; return 0; }
#define clock_gettime(id, t) fake_clock(t)
#include "aa_core.c"
static aa_t g_ra;
static void quiet(const char *f, ...) { (void)f; }
void rp_time(unsigned long long us) { g_fake_us = 1000000000ULL + us; }
void rp_tick(void) { hud_tick(&g_ra); }
void rp_end(void) { hud_end(&g_ra); }
void rp_begin(void)
{
    g_ra.lg = quiet; g_proj = 1; hud_cfg(&g_ra);      /* no hud.txt here: everything reset */
    g_hud = HUD_ON; g_hud_send = 1;
}
void rp_proj(int on) { g_proj = on; }
void rp_nav(int id, const unsigned char *b, unsigned n) { hud_nav(&g_ra, id, b, n); }
