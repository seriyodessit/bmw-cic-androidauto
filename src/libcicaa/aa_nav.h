/* aa_nav.h - hud-nav rc1: Android Auto navigation status channel, LOG ONLY.
 * Included by aa_core.c after aa_audio.h. Docs: docs/HUD-NAV-RESEARCH.md.
 *
 * OPT-IN: only when nav.txt starts with "on". No nav.txt = nothing declared, nothing
 * changes (the service discovery response is byte-identical to v4.6.4).
 *   nav.txt: on [img] [ms=N] [w=N] [h=N] [type=N]
 *     on     declare channel 8 = NavigationStatusService (ChannelDescriptor field 8)
 *     img    instrument_cluster_type IMAGE (phone adds a maneuver bitmap); default ENUM
 *     ms=N   minimum_interval_ms (100..10000, default 500)
 *     w/h    image size for img (16..256, default 64x64), colour depth 16
 *     type=N raw enum value (overrides img/ENUM; the field values come from open-source
 *            re-implementations, not from Google: if the phone does not send turn events
 *            with one value, the other package tries the other one)
 * Nothing is sent to the phone on this channel and nothing goes to the car: the
 * messages are decoded generically into the libcicaa log, images (PNG) are saved to
 * logs/navNNN.png (max 40 per connection, only if the logs dir exists). */
#define AAP_NAV_TXT AAP_DIR "/nav.txt"
static int read_small(const char *path, char *b, int size);   /* aa_core.c */
enum { CH_NAV = 8 };
static int g_nav_on, g_nav_img, g_nav_ms = 500, g_nav_w = 64, g_nav_h = 64, g_nav_type = -1;
static unsigned g_nav_pngs, g_nav_msgs;

static int nav_num(const char *b, const char *key, int lo, int hi, int def)
{
    const char *p = strstr(b, key);
    int v = 0, any = 0;
    if (!p) return def;
    p += strlen(key);
    while (*p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); any = 1; if (v > 100000) break; }
    return (any && v >= lo && v <= hi) ? v : def;
}
static void nav_cfg(aa_t *a)
{
    char b[96];
    const char *p = b;
    g_nav_on = 0; g_nav_pngs = 0; g_nav_msgs = 0;
    if (!read_small(AAP_NAV_TXT, b, sizeof b)) return;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (!(p[0] == 'o' && p[1] == 'n')) return;
    g_nav_on = 1;
    g_nav_img = strstr(p, "img") != 0;
    g_nav_ms = nav_num(p, "ms=", 100, 10000, 500);
    g_nav_w = nav_num(p, "w=", 16, 256, 64);
    g_nav_h = nav_num(p, "h=", 16, 256, 64);
    g_nav_type = nav_num(p, "type=", 0, 15, -1);
    a->lg("NAV cfg: on %s ms=%d img %dx%d type=%d", g_nav_img ? "IMAGE" : "ENUM", g_nav_ms,
          g_nav_w, g_nav_h, g_nav_type);
}
/* ChannelDescriptor { 1 channel_id = 8, 8 navigation_channel { 1 minimum_interval_ms,
 *   2 type (IMAGE = 1, ENUM = 2 per aasdk/headunit), 3 image_options { 1 w, 2 h, 3 depth } } } */
static void nav_discovery(pb_t *sd)
{
    pb_t ch, sub, img;
    int type;
    if (!g_nav_on) return;
    type = g_nav_type >= 0 ? g_nav_type : g_nav_img ? 1 : 2;
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub); memset(&img, 0, sizeof img);
    pb_u(&sub, 1, (unsigned long)g_nav_ms);
    pb_u(&sub, 2, (unsigned long)type);
    pb_u(&img, 1, (unsigned long)g_nav_w); pb_u(&img, 2, (unsigned long)g_nav_h); pb_u(&img, 3, 16);
    pb_msg(&sub, 3, &img);
    pb_u(&ch, 1, CH_NAV); pb_msg(&ch, 8, &sub); pb_msg(sd, 1, &ch);
}
static void nav_save_png(aa_t *a, const unsigned char *p, size_t n)
{
    char path[160];
    int fd;
    if (g_nav_pngs >= 40 || access(AAP_LOGDIR, 0) != 0) return;
    snprintf(path, sizeof path, AAP_LOGDIR "/nav%03u.png", g_nav_pngs++);
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    if (write(fd, p, n) != (int)n) a->lg("NAV png write short");
    close(fd);
    a->lg("NAV image %u bytes -> %s", (unsigned)n, path);
}
/* generic protobuf dump, one line, nested messages one level deep */
static int nav_var(const unsigned char **pp, const unsigned char *e, unsigned long *v)
{
    const unsigned char *p = *pp; unsigned long r = 0; int s = 0;
    /* unsigned long is 32 bits on SH4: shifting by >= 32 is UB, keep the low 32 bits only
     * (negative int32/int64 = 10-byte varints show as their uint32 value) */
    while (p < e && s < 70) { if (s < 32) r |= (unsigned long)(*p & 0x7f) << s; s += 7; if (!(*p++ & 0x80)) { *v = r; *pp = p; return 0; } }
    return -1;
}
static int nav_ok(const unsigned char *p, const unsigned char *e)   /* parses as protobuf to the end */
{
    unsigned long key, v;
    while (p < e) {
        if (nav_var(&p, e, &key) || (key >> 3) == 0) return 0;
        switch (key & 7) {
        case 0: if (nav_var(&p, e, &v)) return 0; break;
        case 2: if (nav_var(&p, e, &v) || v > (unsigned long)(e - p)) return 0; p += v; break;
        case 5: if (e - p < 4) return 0; p += 4; break;
        case 1: if (e - p < 8) return 0; p += 8; break;
        default: return 0;
        }
    }
    return 1;
}
static void nav_dump(aa_t *a, const unsigned char *b, size_t n, char *o, size_t on, int depth)
{
    const unsigned char *p = b, *e = b + n;
    size_t k = strlen(o);
    while (p < e && k + 40 < on) {
        unsigned long key, v, i; int f, wt, txt;
        if (nav_var(&p, e, &key)) break;
        f = (int)(key >> 3); wt = (int)(key & 7);
        if (wt == 0) { if (nav_var(&p, e, &v)) break; k += snprintf(o + k, on - k, " %d=%lu", f, v); }
        else if (wt == 2) {
            if (nav_var(&p, e, &v) || v > (unsigned long)(e - p)) break;
            if (v >= 8 && p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') {
                k += snprintf(o + k, on - k, " %d=PNG[%lu]", f, v); nav_save_png(a, p, v);
            } else {
                for (txt = 1, i = 0; i < v; ++i) if (p[i] < 0x20 && p[i] != '\t') { txt = 0; break; }
                if (txt) k += snprintf(o + k, on - k, " %d=str[%lu]", f, v);   /* street names, addresses: never in the log */
                else if (depth < 2 && v && nav_ok(p, p + v)) {
                    k += snprintf(o + k, on - k, " %d={", f); o[k] = 0;
                    nav_dump(a, p, v, o, on, depth + 1); k = strlen(o);
                    k += snprintf(o + k, on - k, " }");
                } else k += snprintf(o + k, on - k, " %d=bytes[%lu]", f, v);
            }
            p += v;
        }
        else if (wt == 5 && e - p >= 4) { k += snprintf(o + k, on - k, " %d=f32", f); p += 4;   /* no value: text can look like this */ }
        else if (wt == 1 && e - p >= 8) { k += snprintf(o + k, on - k, " %d=f64", f); p += 8; }
        else { k += snprintf(o + k, on - k, " ?wt%d", wt); break; }
    }
    if (k >= on) k = on - 1;
    o[k] = 0;
}
/* message ids per aasdk (unverified): 0x8003 STATUS, 0x8004 TURN_EVENT,
 * 0x8005 DISTANCE_EVENT; newer phones may use other ids (NavigationState etc.). */
static const char *nav_name(int id)
{
    switch (id) {
    case 0x8001: return "NAV_START?"; case 0x8002: return "NAV_STOP?";
    case 0x8003: return "STATUS"; case 0x8004: return "TURN_EVENT"; case 0x8005: return "DISTANCE_EVENT";
    case 0x8006: return "NAV_STATE?"; case 0x8007: return "CURRENT_POSITION?";
    default: return "?";
    }
}
static int nav_dispatch(aa_t *a, int id, const unsigned char *b, size_t n)
{
    char o[600];
    o[0] = 0;
    ++g_nav_msgs;
    nav_dump(a, b, n, o, sizeof o, 0);
    a->lg("NAV rx #%u id=0x%04x %s len=%u:%s", g_nav_msgs, id, nav_name(id), (unsigned)n, o);
    return 0;   /* never ends the session */
}
