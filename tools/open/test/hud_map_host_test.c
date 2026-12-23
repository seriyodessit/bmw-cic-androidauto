/* hud-draw rc1: maneuver/distance mapping + icon geometry of aa_hud.h (host, includes aa_core.c).
 * Every AA NextTurnEnum 0..20 x side 0..4 x roundabout angles: polygon inside 0..63, <= 16 points,
 * expected icon per enum; distance texts per unit. Compiled like sd_host_test.c (hud_compare.sh flags). */
#include "aa_core.c"
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL " __VA_ARGS__); printf("\n"); ++fails; } } while (0)
static char lgbuf[2000];
static void map_lg(const char *f, ...) { va_list v; size_t k = strlen(lgbuf); va_start(v, f); vsnprintf(lgbuf + k, sizeof lgbuf - k, f, v); va_end(v); }
/* the whole table: icon per type for side 1, 2, 3, and none for a missing or unknown side */
static const signed char want[21][3] = {{0,0,0}, {8,8,8}, {1,1,1}, {2,2,0}, {3,3,0}, {4,4,0}, {5,5,0}, {2,2,0}, {2,2,0}, {2,2,0}, {2,2,1},
    {6,6,6}, {6,6,6}, {6,6,6}, {1,1,1}, {0,0,0}, {0,0,0}, {0,0,0}, {0,0,0}, {7,7,7}, {0,0,0}};
int main(void)
{
    hud_frame_t f; hud_pt_t p[16]; int ev, side, ang, n, i, w;
    CHECK(HI_STRAIGHT == 1 && HI_SLIGHT == 2 && HI_TURN == 3 && HI_SHARP == 4 && HI_UTURN == 5 && HI_ROUND == 6 && HI_DEST == 7 && HI_START == 8, "icon numbers");
    for (ev = 0; ev <= 20; ++ev) for (side = 0; side <= 4; ++side) for (ang = 0; ang <= 375; ang += 15) {
        memset(&f, 0x55, sizeof f);
        hud_map_turn(&f, (unsigned long)side, (unsigned long)ev, 2, (unsigned long)ang);
        n = hud_poly(&f, p);
        CHECK(n <= 16, "ev %d n %d", ev, n);
        for (i = 0; i < n; ++i) CHECK(p[i].x >= 0 && p[i].x <= 63 && p[i].y >= 0 && p[i].y <= 63, "ev %d pt out", ev);
        w = side >= 1 && side <= 3 ? want[ev][side - 1] : ev == 10 || want[ev][2] == 0 ? 0 : want[ev][2];
        if (w == HI_STRAIGHT && ang && ang != 180) w = 0;
        CHECK(f.icon == w, "ev %d side %d angle %d icon %d", ev, side, ang, f.icon);
        CHECK(f.left == (side == 1 && w >= HI_SLIGHT && w <= HI_ROUND), "ev %d side %d left", ev, side);
        CHECK(f.exitno == (w == HI_ROUND ? 2 : 0) && f.angle == (w == HI_ROUND && (side == 1 || side == 2) && ang <= 360 ? ang : 0), "ev %d round", ev);
        CHECK((n == 0) == (w == HI_NONE || w == HI_START || (w == HI_ROUND && !f.angle)), "ev %d poly/none", ev);
    }
    /* roundabout exit direction: 90 = right (east), 180 = ahead (north), 270 = left (west); tip = point 3 */
    memset(&f, 0, sizeof f); hud_map_turn(&f, 2, 13, 1, 90);  hud_poly(&f, p); CHECK(p[3].x > 50 && p[3].y > 24 && p[3].y < 36, "rb 90 tip %d,%d", p[3].x, p[3].y);
    memset(&f, 0, sizeof f); hud_map_turn(&f, 2, 13, 2, 180); hud_poly(&f, p); CHECK(p[3].y < 10 && p[3].x > 28 && p[3].x < 36, "rb 180 tip %d,%d", p[3].x, p[3].y);
    memset(&f, 0, sizeof f); hud_map_turn(&f, 2, 13, 3, 270); hud_poly(&f, p); CHECK(p[3].x < 14, "rb 270 tip %d,%d", p[3].x, p[3].y);
    memset(&f, 0, sizeof f); hud_map_turn(&f, 1, 4, 0, 0); hud_poly(&f, p); CHECK(p[4].x < 10, "turn left tip %d", p[4].x);
    memset(&f, 0, sizeof f); hud_map_turn(&f, 2, 4, 0, 0); hud_poly(&f, p); CHECK(p[4].x > 54, "turn right tip %d", p[4].x);
    hud_map_dist(&f, 260000, 1); CHECK(!strcmp(f.dist, "260") && !strcmp(f.unit, "m"), "260 m: %s %s", f.dist, f.unit);
    hud_map_dist(&f, 1500, 3);   CHECK(!strcmp(f.dist, "1.5") && !strcmp(f.unit, "km"), "1.5 km: %s %s", f.dist, f.unit);
    hud_map_dist(&f, 1900, 2);   CHECK(!strcmp(f.dist, "1.9") && !strcmp(f.unit, "km"), "1.9 km (Waze): %s", f.dist);
    hud_map_dist(&f, 12000, 2);  CHECK(!strcmp(f.dist, "12") && !strcmp(f.unit, "km"), "12 km");
    hud_map_dist(&f, 0, 1);      CHECK(!strcmp(f.dist, "0") && !strcmp(f.unit, "m"), "0 m");
    hud_map_dist(&f, 500000, 9); CHECK(!f.dist[0] && !f.unit[0], "bad unit -> no text");
    hud_map_dist(&f, (unsigned long)-1, 1); CHECK(!f.dist[0], "huge -> no text");
    /* hud-send: cicaa_hud() only with "send", only while projected, stale after 10 s */
    {
        static aa_t a; int v[4]; char d[12], u[4];
        static const unsigned char turn[] = {0x10, 1, 0x18, 4}, dist[] = {0x08, 0x84, 2, 0x18, 0xa0, 0xef, 0x0f, 0x20, 1}, stop[] = {0x08, 2};
        a.lg = map_lg; g_hud = HUD_ON; g_proj = 1; g_hud_navst = -1; g_hf_have = 0; memset(&g_hf, 0, sizeof g_hf);
        hud_nav(&a, 0x8004, turn, sizeof turn); hud_nav(&a, 0x8005, dist, sizeof dist); hud_tick(&a);
        CHECK(!cicaa_hud(v, d, u), "frame without send");
        g_hud_send = 1; hud_tick(&a);
        CHECK(cicaa_hud(v, d, u) && v[0] == HI_TURN && v[1] == 1 && !strcmp(d, "260") && !strcmp(u, "m"), "frame %d %d %s %s", v[0], v[1], d, u);
        { static const unsigned char next[] = {0x10, 2, 0x18, 5}, far[] = {0x18, 0xc0, 0x84, 0x3d, 0x20, 1}, turnonly[] = {0x18, 4}, reroute[] = {0x08, 3}, on[] = {0x08, 1};
          hud_nav(&a, 0x8004, next, sizeof next); hud_tick(&a);
          CHECK(cicaa_hud(v, d, u) && v[0] == HI_TURN && v[1] == 1 && !strcmp(d, "260"), "new arrow with the old distance");
          hud_nav(&a, 0x8005, far, sizeof far); hud_tick(&a);
          CHECK(cicaa_hud(v, d, u) && v[0] == HI_SHARP && v[1] == 0 && !strcmp(d, "1000"), "new turn %d %d %s", v[0], v[1], d);
          hud_nav(&a, 0x8004, turnonly, sizeof turnonly); hud_nav(&a, 0x8005, dist, sizeof dist); hud_tick(&a);
          CHECK(cicaa_hud(v, d, u) && v[0] == HI_NONE, "turn without a side");
          hud_nav(&a, 0x8003, reroute, sizeof reroute); hud_nav(&a, 0x8005, dist, sizeof dist); hud_tick(&a); CHECK(!cicaa_hud(v, d, u), "rerouting");
          hud_nav(&a, 0x8003, on, sizeof on); hud_nav(&a, 0x8005, dist, sizeof dist); hud_tick(&a); CHECK(!cicaa_hud(v, d, u), "distance before the turn");
          hud_nav(&a, 0x8004, turn, sizeof turn); hud_nav(&a, 0x8005, dist, sizeof dist); hud_tick(&a); CHECK(cicaa_hud(v, d, u), "again"); }
        g_hud_rx -= 11000000ULL; hud_nav(&a, 0x8004, turn, sizeof turn); hud_tick(&a); CHECK(!cicaa_hud(v, d, u), "stale frame");
        hud_nav(&a, 0x8005, dist, sizeof dist); hud_tick(&a); CHECK(cicaa_hud(v, d, u), "fresh again");
        g_proj = 0; hud_tick(&a); CHECK(!cicaa_hud(v, d, u), "AA in the background"); g_proj = 1; hud_tick(&a);
        hud_nav(&a, 0x8003, stop, sizeof stop); hud_tick(&a); CHECK(!cicaa_hud(v, d, u), "navigation stopped");
    }
    {   /* the log: message kind and numbers, never a street name: plain, UTF-8, nested, with a control character, unknown message */
        static const unsigned char turn[] = {0x0a,8,'R','u','e',' ','H','a','u','t',0x10,1,0x18,4,0x28,0,0x30,0}, utf[] = {0x0a,4,0xd0,0xa0,0xd1,0x83,0x18,14},
            deep[] = {0x0a,8,0x0a,4,'M','e','i','r',0x18,3}, ctl[] = {0x12,5,'M','e',1,'i','r', 0x1a,3,1,'M','e'};
        aa_t a; memset(&a, 0, sizeof a); a.lg = map_lg; lgbuf[0] = 0; g_nav_msgs = 0;
        nav_dispatch(&a, 0x8004, turn, sizeof turn); nav_dispatch(&a, 0x8004, utf, sizeof utf); nav_dispatch(&a, 0x8006, deep, sizeof deep); nav_dispatch(&a, 0x8009, ctl, sizeof ctl);
        CHECK(!strstr(lgbuf, "Haut") && !strstr(lgbuf, "Mei") && !strstr(lgbuf, "\xd0") && !strstr(lgbuf, "52 75") && !strstr(lgbuf, "4d65") && !strstr(lgbuf, "7269"), "street name in the log: %s", lgbuf);
        CHECK(strstr(lgbuf, "id=0x8004 TURN_EVENT len=18: 1=str[8] 2=1 3=4 5=0 6=0") && strstr(lgbuf, "1=str[4] 3=14") && strstr(lgbuf, "id=0x8006") && strstr(lgbuf, "1={ 1=str[4] 3=3 }") && strstr(lgbuf, "3=bytes[3]"), "kinds: %s", lgbuf);
    }
    if (fails) { printf("HUD MAP: %d FAILED\n", fails); return 1; }
    printf("HUD MAP OK (21 types x 5 sides x 26 angles, distances, order of events)\n");
    return 0;
}
