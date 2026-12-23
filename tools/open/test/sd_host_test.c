/* hudlog rc3 host test: the SERVICE_DISCOVERY_RESPONSE (incl. VideoConfiguration) exactly as
 * libcicaa's dispatch() builds it for an SD request, compiled from a given source tree
 * (#include "aa_core.c", -I <tree>/src/libcicaa). AAP_DIR is redirected to a temp settings dir
 * by sd_compare.sh (patched copy of aap_paths.h first on the include path).
 *   sd_host_test <layout_margin_h> <layout_dpi>
 * layout = what the plugin passes to cicaa_set_layout() before cicaa_start():
 *   AAPlugin.cpp: wide = g_e61 && screen_mode() == 1 (zoom.on, no wide.on) && !video.txt
 *   -> (210, 120); otherwise (0, 0). wide.on = screen mode 2 = (0, 0).
 * Output: "SDHEX <hex of the plaintext frame>", "VIDEO <decoded VideoConfiguration>", log lines.
 * Nothing goes to USB/TLS: enc = 0, the transport only captures.
 * hud-draw rc1: optional 3rd argument "nav" = afterwards feed a fixed channel-8 sequence (real
 * values from car log 20261130m: STATUS, TURN_EVENT turn left, DISTANCE_EVENTs, roundabout exit 1,
 * STATUS inactive) through dispatch() and, if the tree has aa_hud.h, hud_tick()/hud_end(), so the
 * full log of old and new trees can be compared (hud_compare.sh). */
#include "aa_core.c"
static unsigned char g_cap[70000];
static int g_capn;
static int t_send(void *c, const unsigned char *b, int n)
{
    (void)c;
    if (g_capn + n > (int)sizeof g_cap) return -1;
    memcpy(g_cap + g_capn, b, (size_t)n); g_capn += n;
    return n;
}
static void t_lg(const char *f, ...)
{
    va_list ap; va_start(ap, f); printf("LOG "); vprintf(f, ap); printf("\n"); va_end(ap);
}
static int rd(const unsigned char **p, const unsigned char *e, unsigned long *v)
{
    unsigned long r = 0; int s = 0;
    while (*p < e && s < 64) { unsigned char c = *(*p)++; r |= (unsigned long)(c & 0x7f) << s; s += 7; if (!(c & 0x80)) { *v = r; return 0; } }
    return -1;
}
/* find field f (length-delimited) in [p,e); returns its body */
static const unsigned char *fld(const unsigned char *p, const unsigned char *e, unsigned want, int nth, size_t *len)
{
    unsigned long k, v;
    while (p < e) {
        if (rd(&p, e, &k)) return 0;
        if ((k & 7) == 0) { if (rd(&p, e, &v)) return 0; continue; }
        if ((k & 7) != 2) return 0;
        if (rd(&p, e, &v)) return 0;
        if ((k >> 3) == want && nth-- == 0) { *len = v; return p; }
        p += v;
    }
    return 0;
}
static void dump(const unsigned char *p, const unsigned char *e)
{
    unsigned long k, v;
    while (p < e) {
        if (rd(&p, e, &k)) break;
        if ((k & 7) == 0) { rd(&p, e, &v); printf(" %lu=%lu", k >> 3, v); }
        else if ((k & 7) == 2) { rd(&p, e, &v); printf(" %lu={", k >> 3); dump(p, p + v); printf(" }"); p += v; }
        else break;
    }
}
static void pbv(unsigned char *o, int *k, unsigned long v) { while (v >= 0x80) { o[(*k)++] = (unsigned char)(v | 0x80); v >>= 7; } o[(*k)++] = (unsigned char)v; }
static void nav_feed(aa_t *a, int id, const char *street, const long *kv, int nkv)
{
    int k = 2, i, stage = 4; char sum[160];
    a->msg[0] = (unsigned char)(id >> 8); a->msg[1] = (unsigned char)id;
    if (street) { a->msg[k++] = 0x0a; pbv(a->msg, &k, strlen(street)); memcpy(a->msg + k, street, strlen(street)); k += (int)strlen(street); }
    for (i = 0; i < nkv; i += 2) { pbv(a->msg, &k, (unsigned long)(kv[i] << 3)); pbv(a->msg, &k, (unsigned long)kv[i + 1]); }
    a->msg_ch = 8; a->msg_flags = 0x0b; a->msgn = (size_t)k;
    if (dispatch(a, &stage, sum, sizeof sum)) printf("FAIL nav dispatch\n");
}
static void nav_seq(aa_t *a)
{
    static const long st1[] = {1, 1}, st2[] = {1, 2};
    static const long t1[] = {2, 1, 3, 4, 5, 0, 6, 0}, t2[] = {2, 2, 3, 13, 5, 1, 6, 90}, t3[] = {2, 3, 3, 1, 5, 0, 6, 0};
    static const long d1[] = {1, 259, 2, 34, 3, 260000, 4, 1}, d2[] = {1, 256, 2, 33, 3, 260000, 4, 1},
                      d3[] = {1, 120, 2, 15, 3, 120000, 4, 1}, d4[] = {1, 1500, 2, 90, 3, 1500, 4, 3};
    nav_feed(a, 0x8003, 0, st1, 2);
    nav_feed(a, 0x8004, "Main Street", t1, 8);
    nav_feed(a, 0x8005, 0, d1, 8);
    nav_feed(a, 0x8005, 0, d2, 8);
    usleep(350000);
    nav_feed(a, 0x8005, 0, d3, 8);
    usleep(350000);
#ifdef AAP_HUD_TXT
    hud_tick(a);
#endif
    nav_feed(a, 0x8004, "N92 Bd Isabelle Brunell", t2, 8);
    usleep(350000);
    nav_feed(a, 0x8005, 0, d4, 8);
    usleep(350000);
    nav_feed(a, 0x8004, "Station Road", t3, 8);
    usleep(350000);
#ifdef AAP_HUD_TXT
    g_proj = 0; hud_tick(a);            /* AA leaves the foreground */
    g_proj = 1; hud_tick(a);            /* and comes back */
#endif
    nav_feed(a, 0x8003, 0, st2, 2);
#ifdef AAP_HUD_TXT
    hud_end(a);
#endif
}
int main(int argc, char **argv)
{
    static aa_t a;
    aa_transport_t t;
    int stage = 0, i;
    char sum[160];
    const unsigned char *sd, *e;
    if (argc != 3 && argc != 4) { fprintf(stderr, "usage: %s margin_h dpi [nav]\n", argv[0]); return 2; }
    memset(&t, 0, sizeof t); t.send = t_send;
    a.t = &t; a.lg = t_lg; a.enc = 0;
    cicaa_set_layout(atoi(argv[1]), atoi(argv[2]));
    a.msg_ch = CH_CONTROL; a.msg_flags = 0x0b; a.msg[0] = 0; a.msg[1] = M_SD_REQ; a.msgn = 2;
    if (dispatch(&a, &stage, sum, sizeof sum) || stage != 4 || g_capn < 6) { printf("FAIL dispatch\n"); return 1; }
    printf("SDHEX ");
    for (i = 0; i < g_capn; ++i) printf("%02x", g_cap[i]);
    printf("\n");
    sd = g_cap + 6; e = g_cap + g_capn;                       /* 4 frame header + 2 msg id */
    for (i = 0; ; ++i) {                                      /* ServiceDiscoveryResponse.1 = channels */
        size_t n, m; const unsigned char *ch = fld(sd, e, 1, i, &n), *vs, *vc;
        unsigned long k, id = 0; const unsigned char *q = ch;
        if (!ch) break;
        if (rd(&q, ch + n, &k) == 0 && k == 8) rd(&q, ch + n, &id);
        printf("CHANNEL %lu:", id); dump(ch, ch + n); printf("\n");
        if (id == 3 && (vs = fld(ch, ch + n, 3, 0, &m)) && (vc = fld(vs, vs + m, 4, 0, &n))) {
            printf("VIDEO"); dump(vc, vc + n); printf("\n");
        }
    }
    printf("UI_H %d\n", cicaa_layout());
    if (argc == 4 && !strcmp(argv[3], "nav")) nav_seq(&a);
    return 0;
}
