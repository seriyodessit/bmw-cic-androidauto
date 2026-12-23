/* v4.6-net host test: phone selection (src/libcicaa/aa_usbsel.h). Car 29.11: with the TRENDnet
 * USB-Ethernet adapter on the hub, Connect did nothing; v4.5.2 always retried the first class-ff
 * device. Checks: the adapter is never a candidate, the phone is found whatever the order, a
 * candidate whose AOA switch failed is skipped and the next one is tried, every device is logged. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
typedef struct { unsigned vendor, device, dclass, subclass, protocol; } usbd_device_ident_t;
typedef struct { unsigned char path, devno; unsigned short generation; usbd_device_ident_t ident;
                 unsigned config, iface, alternate; } usbd_device_instance_t;
#define APPLE_VID 0x05ac
#define ASIX_VID 0x0b95
static char g_log[8192];
static void LGf(const char *fmt, ...)
{
    va_list ap; size_t n = strlen(g_log);
    va_start(ap, fmt); vsnprintf(g_log + n, sizeof g_log - n - 1, fmt, ap); va_end(ap);
    strcat(g_log, "\n");
}
static void (*LG)(const char *, ...) = LGf;
#include "aa_usbsel.h"
static int fails;
#define CHECK(c, w) do { printf("%s %s\n", (c) ? "ok  " : "FAIL", w); if (!(c)) ++fails; } while (0)
static usbd_device_instance_t D(int devno, unsigned v, unsigned p, unsigned c)
{
    usbd_device_instance_t d; memset(&d, 0, sizeof d);
    d.path = 0; d.devno = (unsigned char)devno; d.ident.vendor = v; d.ident.device = p; d.ident.dclass = c;
    return d;
}
int main(void)
{
    usbd_device_instance_t out, hub = D(1, 0x05e3, 0x0608, 0x09), ax = D(2, 0x0b95, 0x772b, 0xff),
        stick = D(3, 0x0951, 0x1666, 0x08), phone = D(4, 0x04e8, 0x6860, 0x00), odd = D(5, 0x1234, 0x5678, 0xff);
    usbd_device_instance_t l1[] = {hub, ax, stick, phone}, l2[] = {phone, ax, hub}, l3[] = {hub, ax, stick}, l4[] = {odd, ax, phone};
    CHECK(pick_phone(l1, 4, 0, 1, &out) && out.devno == 4, "hub + adapter + stick + phone -> phone");
    CHECK(strstr(g_log, "vid=0b95 pid=772b class=ff/00/00 if=0 -> asix-ethernet") != 0, "adapter logged with reason");
    CHECK(strstr(g_log, "-> hub") && strstr(g_log, "-> mass-storage") && strstr(g_log, "-> PHONE CANDIDATE"), "every device logged");
    CHECK(pick_phone(l2, 3, 0, 0, &out) && out.devno == 4, "phone first -> phone");
    CHECK(!pick_phone(l3, 3, 0, 0, &out), "no phone -> nothing (adapter never tried)");
    /* an unknown class-ff device before the phone: tried first, fails AOA, then the phone */
    CHECK(pick_phone(l4, 3, 0, 0, &out) && out.devno == 5, "unknown class-ff device first -> tried first");
    skip_add(&out, 0, 15);
    CHECK(pick_phone(l4, 3, 1, 0, &out) && out.devno == 4, "after its AOA failure -> the phone is tried next");
    CHECK(pick_phone(l4, 3, 16, 0, &out) && out.devno == 5, "skip expires after 15 s");
    /* rc3: a lone phone whose AOA switch failed once is retried at once (v4.5.2 behaviour) */
    {
        usbd_device_instance_t l5[] = {hub, ax, phone}, l6[] = {odd, phone};
        g_nskip = 0;
        CHECK(pick_phone(l5, 3, 0, 0, &out) && out.devno == 4, "lone phone -> phone");
        skip_add(&out, 0, 15);
        CHECK(pick_phone(l5, 3, 1, 0, &out) && out.devno == 4, "lone phone after an AOA failure -> retried next second");
        CHECK(pick_phone(l3, 3, 1, 0, &out) == 0, "... still nothing without a phone (adapter never tried)");
        g_nskip = 0;
        CHECK(pick_phone(l6, 2, 0, 0, &out) && out.devno == 5, "two candidates: first one");
        skip_add(&out, 0, 15);
        CHECK(pick_phone(l6, 2, 1, 0, &out) && out.devno == 4, "... after its failure the second one");
        skip_add(&out, 1, 15);
        CHECK(pick_phone(l6, 2, 2, 0, &out) && out.devno == 5, "... both failed: the older failure is tried");
        skip_add(&out, 2, 15);
        CHECK(pick_phone(l6, 2, 3, 0, &out) && out.devno == 4, "... and then the other one (round robin)");
    }
    printf("USBSEL HOST TEST: %s\n", fails ? "FAILED" : "OK");
    return fails != 0;
}
