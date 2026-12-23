/* dspload: helper for the DM642 video DSP and the installer.
 *
 *   dspload patch <out>        read the car's own DSP image, check it is the known
 *                              version, write a copy with the 800-px patch to <out>
 *   dspload on <patched>       pathmgr_symlink(patched -> original) + DSP reboot
 *   dspload off                remove the link + DSP reboot (stock image)
 *   dspload linked <patched>   exit 0 if the link is active
 *   dspload verify <a> <b>     exit 0 if files are identical
 *   dspload sysreboot          sync + clean CIC reboot (installer)
 *
 * The link lives in RAM (procnto prefix): a CIC reboot always restores the stock
 * image; flash is never modified. dev-dspipc reloads the firmware from its stored
 * filename= on DSPIPC_REBOOT, so the link redirects it to the patched copy.
 *
 * DSP patch (dvd_dm642.bin, 2363004 bytes, TI boot table, big-endian words):
 *   file 0x094518: 0x02016829 -> 0x02019029  vddSetupDecoder width check 720 -> 800
 *                                            (C64x "mvk 0x2d0,a4" at 0x81f147e4)
 *   file 0x1ddcfc: 0x02801728 -> 0x028019a8  H.264 SPS pic_width_in_mbs limit 46 -> 51
 *                                            (C64x "mvk 0x2e,a5" at 0x819527ec)
 *   file 0x09ba68: 0x000c0275 -> 0x00000001  late-frame skip counter: the store
 *                                            "stw A0,*A3" at 0x81f1bd34 becomes a NOP
 *                                            (p-bit kept, so the execute packet is unchanged)
 *
 * Why the third patch: after one late frame the DVD firmware computes how many
 * frames it is behind and then silently drops that many following frames (it saw
 * values like 39). A DVD always delivers new frames, Android Auto does not: it only
 * sends a frame when the screen changes. So after e.g. fast scrolling the picture
 * froze until N more frames had arrived (tilting the controller "helped" because it
 * produces new frames). With the counter store removed a late frame is simply shown
 * late and the next frames are shown normally.
 *
 * Second table (port to CIC E61 firmware 4.6.11, LxH_E_I09471A_CL34325_ece):
 * dvd_dm642.bin 2026684 bytes, an older DSP build. Selected only when the size AND
 * the CRC32 of the whole file match (stock 0x848a9de7, or 0xd157ce3a = already
 * patched, i.e. the RAM link is active), so an unknown image is never patched.
 *   file 0x065874: 0x02016829 -> 0x02019029  same width check 720 -> 800
 *                                            ("mvk 0x2d0,a4" at 0x81ee5b40, followed by
 *                                            "mvk 0x240,b31" height 576 and cmpgt)
 *   file 0x18dd9c: 0x02801728 -> 0x028019a8  same SPS width_in_mbs limit 46 -> 51
 *                                            ("mvk 0x2e,a5" at 0x8194548c, between the
 *                                            mbs product and the 0x654 = 1620 = 45*36 check)
 *   file 0x05d0b8: 0x00140274 -> 0x00000000  same skip counter: "stw a0,*a5" at
 *                                            0x81edd384 (a5 = 0x818c159c), the store right
 *                                            before printf "Skip %d frames (skipped=%d)";
 *                                            p-bit was 0, so NOP with p-bit 0.
 * Verified by disassembly of the user's image (tools/stick/dsp_patch_check.py).
 * Output only to stdout. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <devctl.h>
#include <sys/stat.h>
#include <sys/pathmgr.h>
#include <sys/sysmgr.h>
#include "aap_paths.h"

#define ORIG AAP_DSP_ORIG
#define DEV  "/dev/dspipc/dm642.0/ctrl"   /* libdspipc opens "%s/ctrl" O_RDWR */
#define DSPIPC_REBOOT 0x8004050c
#define IMG_SIZE 2363004L

static const struct { long off; unsigned old_w, new_w; } kPatch[] = {
    { 0x094518L, 0x02016829u, 0x02019029u },
    { 0x1ddcfcL, 0x02801728u, 0x028019a8u },
    { 0x09ba68L, 0x000c0275u, 0x00000001u },   /* no frame dropping after a late frame */
};
#define NPATCH ((int)(sizeof kPatch / sizeof kPatch[0]))

/* E61 4.6.11 image: only with exact size + CRC32 (see header). */
#define IMG2_SIZE        2026684L
#define IMG2_CRC_STOCK   0x848a9de7u
#define IMG2_CRC_PATCHED 0xd157ce3au
static const struct { long off; unsigned old_w, new_w; } kPatch2[] = {
    { 0x065874L, 0x02016829u, 0x02019029u },   /* width 720 -> 800 */
    { 0x18dd9cL, 0x02801728u, 0x028019a8u },   /* SPS width_in_mbs 46 -> 51 */
    { 0x05d0b8L, 0x00140274u, 0x00000000u },   /* no frame dropping after a late frame */
};
#define NPATCH2 ((int)(sizeof kPatch2 / sizeof kPatch2[0]))

static unsigned crc32_buf(const unsigned char *p, long n)
{
    static unsigned t[256]; static int init;
    unsigned c; long i; int k;
    if (!init) {
        for (i = 0; i < 256; i++) { c = (unsigned)i; for (k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; t[i] = c; }
        init = 1;
    }
    c = 0xffffffffu;
    for (i = 0; i < n; i++) c = t[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static int dsp_reboot(void)
{
    int fd, rc, arg = 0;
    fd = open(DEV, O_RDWR);
    if (fd < 0) { printf("REBOOT open %s err=%d\n", DEV, errno); return 2; }
    rc = devctl(fd, DSPIPC_REBOOT, &arg, sizeof arg, NULL);
    printf("DSP_REBOOT rc=%d\n", rc);
    close(fd);
    return rc == EOK ? 0 : 3;
}

/* 0 if identical */
static int same(const char *a, const char *b)
{
    static unsigned char x[4096], y[4096];
    int fa = open(a, O_RDONLY), fb = open(b, O_RDONLY), na, nb, r = 1;
    if (fa >= 0 && fb >= 0) {
        for (;;) {
            na = read(fa, x, sizeof x); nb = read(fb, y, sizeof y);
            if (na != nb || na < 0) break;
            if (na == 0) { r = 0; break; }
            if (memcmp(x, y, na)) break;
        }
    }
    if (fa >= 0) close(fa);
    if (fb >= 0) close(fb);
    return r;
}

static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static void put_be32(unsigned char *p, unsigned v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static int patch(const char *out)
{
    unsigned char *img; long n; int fd, i; char tmp[256];
    fd = open(ORIG, O_RDONLY);
    if (fd < 0) { printf("PATCH open %s err=%d\n", ORIG, errno); return 1; }
    n = lseek(fd, 0, SEEK_END); lseek(fd, 0, SEEK_SET);
    if (n != IMG_SIZE && n != IMG2_SIZE) { printf("PATCH unknown DSP image size %ld (want %ld or %ld)\n", n, IMG_SIZE, IMG2_SIZE); close(fd); return 1; }
    img = malloc(n);
    if (!img || read(fd, img, n) != n) { printf("PATCH read failed\n"); close(fd); free(img); return 1; }
    close(fd);
    if (n == IMG_SIZE) {
        for (i = 0; i < NPATCH; i++) {
            unsigned w = be32(img + kPatch[i].off);
            if (w == kPatch[i].new_w) continue;          /* already patched (source was an older patched copy) */
            if (w != kPatch[i].old_w) { printf("PATCH unknown DSP image (0x%lx = 0x%08x)\n", kPatch[i].off, w); free(img); return 1; }
            put_be32(img + kPatch[i].off, kPatch[i].new_w);
        }
    } else {
        unsigned crc = crc32_buf(img, n);
        printf("PATCH image2 crc32=0x%08x\n", crc);
        if (crc != IMG2_CRC_STOCK && crc != IMG2_CRC_PATCHED) { printf("PATCH unknown DSP image (crc32 0x%08x)\n", crc); free(img); return 1; }
        for (i = 0; i < NPATCH2; i++) {
            unsigned w = be32(img + kPatch2[i].off);
            if (w == kPatch2[i].new_w) continue;
            if (w != kPatch2[i].old_w) { printf("PATCH unknown DSP image (0x%lx = 0x%08x)\n", kPatch2[i].off, w); free(img); return 1; }
            put_be32(img + kPatch2[i].off, kPatch2[i].new_w);
        }
        if (crc32_buf(img, n) != IMG2_CRC_PATCHED) { printf("PATCH result crc mismatch\n"); free(img); return 1; }
    }
    /* Written in place: /tmp on the CIC is shmem, where rename() fails with
       EXDEV (err=18). The installer verifies and atomically installs the result. */
    (void)tmp;
    unlink(out);
    fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || write(fd, img, n) != n) { printf("PATCH write %s failed err=%d\n", out, errno); if (fd >= 0) close(fd); unlink(out); free(img); return 1; }
    fsync(fd); close(fd); free(img);
    printf("PATCH_OK %s\n", out);
    return 0;
}

static int linked(const char *img)
{
    char b[256]; int n = readlink(ORIG, b, sizeof b - 1);
    if (n <= 0) return 1;
    b[n] = 0;
    return strcmp(b, img) != 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    int rc;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(mode, "verify") && argc > 3) return same(argv[2], argv[3]);
    if (!strcmp(mode, "patch") && argc > 2) return patch(argv[2]);
    if (!strcmp(mode, "linked") && argc > 2) return linked(argv[2]);
    if (!strcmp(mode, "on") && argc > 2) {
        struct stat a, b;
        if (!linked(argv[2])) { printf("DSP_ALREADY_LINKED\n"); return 0; }
        if (stat(argv[2], &a) || stat(ORIG, &b) || a.st_size != b.st_size) { printf("DSP_IMAGE_MISSING_OR_SIZE\n"); return 1; }
        rc = pathmgr_symlink(argv[2], ORIG);
        printf("DSP_LINK rc=%d errno=%d\n", rc, rc ? errno : 0);
        if (rc) return 4;
        return dsp_reboot();
    }
    if (!strcmp(mode, "reset") && argc > 2) {   /* v4.1: cicaalive after a DSP stall; only with the patch linked */
        if (linked(argv[2])) { printf("DSP_NOT_LINKED\n"); return 5; }
        return dsp_reboot();
    }
    if (!strcmp(mode, "off")) {
        rc = pathmgr_unlink(ORIG);
        printf("DSP_UNLINK rc=%d\n", rc);
        return dsp_reboot();
    }
    if (!strcmp(mode, "sysreboot")) {
        printf("SYSREBOOT in 3 s\n"); sync(); sleep(3); sync();
        return sysmgr_reboot();
    }
    printf("usage: dspload patch|on|off|linked|verify|sysreboot ...\n");
    return 1;
}
