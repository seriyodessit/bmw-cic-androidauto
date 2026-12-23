/* v4.6.2 host test: anamorph.txt / geom.txt rules and the H.264 SPS size reader (src/libcicaa/anamorph.h).
 * SPS vectors: x264 (ffmpeg libx264) streams, 800x480 baseline/high/interlaced, 720x404 main (cropping). */
#include <stdio.h>
#include <string.h>
#include "anamorph.h"
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); fails++; } else printf("ok   %s\n", m); } while (0)
static size_t unhex(const char *h, unsigned char *o)
{
    size_t n = 0; unsigned v;
    while (h[0] && h[1] && sscanf(h, "%2x", &v) == 1) { o[n++] = (unsigned char)v; h += 2; }
    return n;
}
static int sps(const char *hex, unsigned *w, unsigned *h, unsigned *p)
{
    unsigned char b[256]; size_t n = unhex(hex, b);
    return ana_find_sps(b, n, 256, w, h, p);
}
int main(void)
{
    ana_cfg_t c; const char *why; unsigned w = 0, h = 0, p = 0;
    /* anamorph.txt */
    CHECK(ana_parse(0, &c) == ANA_OFF && !c.note, "no file = off, silent");
    CHECK(ana_parse("wide\n", &c) == ANA_WIDE && ana_dpi(&c) == ANA_DPI_WIDE && !c.par && !c.note, "wide");
    CHECK(ana_parse("  Normal\r\n", &c) == ANA_NORMAL && ana_dpi(&c) == ANA_DPI_NORMAL, "Normal (case, spaces, CRLF)");
    CHECK(ana_parse("WIDE 180", &c) == ANA_WIDE && ana_dpi(&c) == 180, "wide with dpi");
    CHECK(ana_parse("wide 180 par=17000", &c) == ANA_WIDE && c.par == 17000 && c.dpi == 180, "par= override");
    CHECK(ana_parse("wide 999", &c) == ANA_WIDE && ana_dpi(&c) == ANA_DPI_WIDE && c.note, "dpi out of range -> default + note");
    CHECK(ana_parse("wide par=99", &c) == ANA_WIDE && !c.par && c.note, "par out of range ignored");
    CHECK(ana_parse("wide foo 200", &c) == ANA_WIDE && c.dpi == 200 && c.note, "junk word skipped");
    CHECK(ana_parse("off", &c) == ANA_OFF && !c.note, "off");
    CHECK(ana_parse("default", &c) == ANA_OFF && !c.note, "default");
    CHECK(ana_parse("wider", &c) == ANA_OFF && c.note, "wider is not wide");
    CHECK(ana_parse("", &c) == ANA_OFF && c.note, "empty file = off + note");
    /* geom.txt */
    CHECK(ana_geom_par("0 0 720 480 0 0 1280 480\n", ANA_WIDE, &why) == 17778 && !why, "wide geom -> par 17778");
    CHECK(ana_geom_par("0 0 720 480 160 0 960 480", ANA_NORMAL, &why) == 13333 && !why, "normal geom -> par 13333");
    CHECK(ana_geom_par("0 0 720 480 0 0 1280 480", ANA_NORMAL, &why) == 17778 && why, "mode/geom width differ -> geom wins + note");
    CHECK(ana_geom_par(0, ANA_WIDE, &why) == 0 && why, "no geom.txt -> refused");
    CHECK(ana_geom_par("0 0 720 270 0 0 1280 480", ANA_WIDE, &why) == 0 && why, "today's 720x270 crop -> refused");
    CHECK(ana_geom_par("0 0 720 480 0 0 1280", ANA_WIDE, &why) == 0 && why, "7 numbers -> refused");
    CHECK(ana_geom_par("0 0 720 480 100 0 1280 480", ANA_WIDE, &why) == 0 && why, "outside the panel -> refused");
    CHECK(ana_geom_par("0 0 720 480 0 -1 1280 480", ANA_WIDE, &why) == 0 && why, "negative dy -> refused");
    CHECK(ana_geom_par("0 0 720 480 320 0 640 480", ANA_NORMAL, &why) == 8889, "640 wide -> par 8889 (squeeze < 1 allowed)");
    /* SPS */
    CHECK(sps("000000016742c01fd900c83db0110000030001000003003c0f183248" "0000000168cb83cb20", &w, &h, &p) == 1 && w == 800 && h == 480 && p == 66, "SPS baseline 800x480");
    CHECK(sps("000000016764001facd940c83db0110000030001000003003c0f183196", &w, &h, &p) == 1 && w == 800 && h == 480 && p == 100, "SPS high 800x480");
    CHECK(sps("00000001674d401eeca05a1afcf80880000003008000001e078b16cb", &w, &h, &p) == 1 && w == 720 && h == 404 && p == 77, "SPS main 720x404 (cropping)");
    CHECK(sps("000000016764001facd940c87b6022000003000200000300783e2c5b2c", &w, &h, &p) == 1 && w == 800 && h == 480, "SPS interlaced 800x480");
    CHECK(sps("0000000168cb83cb20000001658888", &w, &h, &p) == 0, "no SPS -> 0");
    CHECK(sps("000000016742c0", &w, &h, &p) == -1, "truncated SPS -> -1");
    if (fails) { printf("ANAMORPH HOST TEST: %d FAILED\n", fails); return 1; }
    printf("ANAMORPH HOST TEST OK\n");
    return 0;
}
