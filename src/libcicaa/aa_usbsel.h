/* aa_usbsel.h - v4.6-net: which USB device is tried as the phone (included by aa_usb_qnx.c and by
 * the host test tools/open/test/usbsel_host_test.c). Needs usbd_device_instance_t, APPLE_VID,
 * ASIX_VID and a logger LG(fmt, ...) (may be 0) defined before inclusion. */
#ifndef AA_USBSEL_H
#define AA_USBSEL_H
/* v4.6-net: phone candidates that failed the AOA switch are skipped for a while, so a
 * class-ff device that is not a phone (USB-Ethernet adapter, ...) listed before the phone can
 * no longer hide it (car 29.11: with the TRENDnet adapter on the hub Connect did nothing).
 * Up to v4.5.2 the FIRST candidate was retried every second and the phone never tried. */
#define MAXSKIP 8
static struct { unsigned char path, devno; int until; } g_skip[MAXSKIP];
static int g_nskip;
static int skip_has(const usbd_device_instance_t *d, int now)
{
    int i;
    for (i = 0; i < g_nskip; ++i)
        if (g_skip[i].path == d->path && g_skip[i].devno == d->devno && now < g_skip[i].until) return 1;
    return 0;
}
static void skip_add(const usbd_device_instance_t *d, int now, int secs)
{
    int i;
    for (i = 0; i < g_nskip; ++i) if (g_skip[i].path == d->path && g_skip[i].devno == d->devno) break;
    if (i == g_nskip) { if (g_nskip < MAXSKIP) ++g_nskip; else i = 0; }
    g_skip[i].path = d->path; g_skip[i].devno = d->devno; g_skip[i].until = now + secs;
    if (LG) LG("USB candidate path=%d devno=%d vid=%04x skipped for %d s while other candidates exist (AOA switch failed)",
               d->path, d->devno, (unsigned)d->ident.vendor, secs);
}
/* why a device is not a phone candidate, 0 = it is one */
static const char *not_phone(const usbd_device_instance_t *d)
{
    unsigned v = d->ident.vendor, c = d->ident.dclass;
    if (v == APPLE_VID) return "apple";
    if (v == ASIX_VID) return "asix-ethernet";
    if (d->iface != 0) return "iface!=0";
    if (c == 0x09) return "hub";
    if (c == 0x08) return "mass-storage";
    if (c == 0x03) return "hid";
    if (c == 0x01) return "audio";
    if (!(c == 0x06 || c == 0xff || c == 0x00 || c == 0xef)) return "class";
    return 0;
}
static int skip_until(const usbd_device_instance_t *d)
{
    int i;
    for (i = 0; i < g_nskip; ++i)
        if (g_skip[i].path == d->path && g_skip[i].devno == d->devno) return g_skip[i].until;
    return 0;
}
/* first phone candidate of list[0..n) not skipped; logs every device with the reason when log != 0.
 * rc3: if EVERY candidate is skipped, the one whose skip ends first is tried anyway, so a lone
 * phone whose AOA switch failed once is retried every second exactly as in v4.5.2 (no 15 s gap
 * inside the 20/30 s connect window); with several candidates they are tried in turn. */
static int pick_phone(const usbd_device_instance_t *list, int n, int now, int log, usbd_device_instance_t *out)
{
    int i, found = 0, best = -1;
    for (i = 0; i < n; ++i)
        if (!not_phone(&list[i]) && (best < 0 || skip_until(&list[i]) < skip_until(&list[best]))) best = i;
    for (i = 0; i < n; ++i) {
        const usbd_device_instance_t *d = &list[i];
        const char *why = not_phone(d);
        if (!why && skip_has(d, now)) {
            int others = 0, j;   /* rc3: another candidate that is not skipped? */
            for (j = 0; j < n; ++j) if (j != i && !not_phone(&list[j]) && !skip_has(&list[j], now)) others = 1;
            if (others || i != best) why = "aoa-failed-recently";
        }
        if (!why && found) why = "another-candidate-first";
        if (log && LG)
            LG("USB dev path=%d devno=%d vid=%04x pid=%04x class=%02x/%02x/%02x if=%d -> %s", d->path, d->devno,
               (unsigned)d->ident.vendor, (unsigned)d->ident.device, (unsigned)d->ident.dclass,
               (unsigned)d->ident.subclass, (unsigned)d->ident.protocol, (int)d->iface, why ? why : "PHONE CANDIDATE");
        if (!why) { *out = *d; found = 1; }
    }
    return found;
}
#endif
