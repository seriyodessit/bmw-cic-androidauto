/* libcicaa.so - Android Auto head-unit protocol for the BMW CIC (QNX 6.3.2 / SH4).
 *
 * Loaded on demand (dlopen) by the AAPlugin HMI plugin from /mnt/hbdebug/aap/.
 * cicaa_start() spawns one worker (512 KB stack):
 *   USB (io-usb client) -> AOA switch -> accessory bulk pipes -> AA version ->
 *   TLS 1.2 (head unit = client) -> service discovery -> video/audio/input channels.
 * Video and audio are handed to the cicaalive process through shared-memory rings
 * (/cicaa_live, /cicaa_audio). Nothing is written to disk.
 *
 * Head-unit certificate/key: /mnt/hbdebug/aap/hu.crt + hu.key (PEM). They are NOT
 * part of this project: the installer copies them from the USB stick (AAHU.CRT,
 * AAHU.KEY). Without them the phone rejects the TLS handshake.
 *
 * Logging: only when /mnt/hbdebug/aap/logs.on exists (toggled by the plugin's
 * "Logs" button). Then lines go to /mnt/hbdebug/aap/logs/cicaa.log. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <pthread.h>
#include "aa_core.h"
#include "aa_usb.h"
#include "cic_entropy.h"
#include "aap_paths.h"

static char g_status[128] = "not started";
static char g_result[192] = "";
static volatile int g_busy = 0;
static int g_logon = 0;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
static double g_t0;
/* v2: buffered log (see AAP_LOG_FLUSH_MS in aap_paths.h). v1 opened, wrote and closed
 * cicaa.log on the HDD for every line from the AA session thread, i.e. the thread that
 * reads USB and pushes video; now a line is only copied into RAM, a small thread writes
 * it every 2 s. At most AAP_LOG_MAX_PER_S lines per second. */
#define LBUF 32768
static char g_lbuf[LBUF];
static unsigned g_llen, g_ldrop, g_lcnt;
static long g_lsec;
static pthread_mutex_t g_lmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_fmu = PTHREAD_MUTEX_INITIALIZER;   /* one writer at a time */
static volatile int g_lthread;
static void lg(const char *fmt, ...)
{
    char line[320];
    int p;
    va_list ap;
    struct timespec ts;
    if (!g_logon) return;
    p = snprintf(line, sizeof line, "[%7.2f] ", now_s() - g_t0);
    va_start(ap, fmt);
    vsnprintf(line + p, sizeof line - p - 1, fmt, ap);
    va_end(ap);
    p = (int)strlen(line);
    line[p++] = '\n';
    clock_gettime(CLOCK_MONOTONIC, &ts);
    pthread_mutex_lock(&g_lmu);
    if (ts.tv_sec != g_lsec) { g_lsec = ts.tv_sec; g_lcnt = 0; }
    if (++g_lcnt > AAP_LOG_MAX_PER_S || g_llen + (unsigned)p > LBUF) g_ldrop++;
    else { memcpy(g_lbuf + g_llen, line, (size_t)p); g_llen += (unsigned)p; }
    pthread_mutex_unlock(&g_lmu);
}
static void lg_flush(void)
{
    static char out[LBUF];
    unsigned n, drop;
    int fd;
    pthread_mutex_lock(&g_fmu);
    pthread_mutex_lock(&g_lmu);
    n = g_llen; memcpy(out, g_lbuf, n); g_llen = 0; drop = g_ldrop; g_ldrop = 0;
    pthread_mutex_unlock(&g_lmu);
    if (n || drop) {
        fd = open(AAP_LOGDIR "/cicaa.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            if (n) write(fd, out, n);
            if (drop) { char t[48]; int k = snprintf(t, sizeof t, "(log lines dropped: %u)\n", drop); write(fd, t, (size_t)k); }
            close(fd);
        }
    }
    pthread_mutex_unlock(&g_fmu);
}
static void *log_thread(void *arg)
{
    struct timespec t = {AAP_LOG_FLUSH_MS / 1000, (AAP_LOG_FLUSH_MS % 1000) * 1000000L};
    (void)arg;
    while (g_lthread) { nanosleep(&t, 0); lg_flush(); }
    return 0;
}
static char g_last_st[128];
/* status text for the plugin; logged only when it changes */
static void st(const char *s)
{
    snprintf(g_status, sizeof g_status, "%s", s);
    if (strcmp(g_last_st, s)) { snprintf(g_last_st, sizeof g_last_st, "%s", s); lg("STATUS %s", s); }
}

int cicaa_entropy(void *d, unsigned char *o, size_t n, size_t *olen)
{
    int fd;
    ssize_t r;
    (void)d;
    *olen = 0;
    fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) fd = open("/dev/random", O_RDONLY);
    /* The CIC has no random device: timing jitter, chained through a RAM-only seed. */
    if (fd < 0) return cic_jitter_entropy(AAP_SEED, o, n, olen);
    r = read(fd, o, n);
    close(fd);
    if (r <= 0) return -0x003C;
    *olen = (size_t)r;
    return 0;
}

/* load whole file + NUL (PEM parser wants the terminator counted) */
static unsigned char *slurp(const char *path, size_t *n)
{
    int fd = open(path, O_RDONLY);
    unsigned char *b;
    long sz;
    if (fd < 0) return 0;
    sz = lseek(fd, 0, SEEK_END);
    lseek(fd, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) { close(fd); return 0; }
    b = malloc((size_t)sz + 1);
    if (!b) { close(fd); return 0; }
    if (read(fd, b, (size_t)sz) != sz) { free(b); close(fd); return 0; }
    close(fd);
    b[sz] = 0;
    *n = (size_t)sz + 1;
    return b;
}

static void *worker(void *arg)
{
    aa_transport_t t;
    aa_pki_t pki;
    unsigned char *crt, *key;
    size_t cn = 0, kn = 0;
    char sum[160], m[64];
    int stage = 0, attempt;
    pthread_t lt;
    (void)arg;
    g_t0 = now_s();
    g_logon = access(AAP_LOGS_ON, F_OK) == 0;
    if (g_logon) mkdir(AAP_LOGDIR, 0755);
    g_last_st[0] = 0;
    if (g_logon) {
        g_lthread = 1;
        if (pthread_create(&lt, 0, log_thread, 0) == 0) pthread_detach(lt); else g_lthread = 0;
    }
    lg("=== libcicaa " AAP_VERSION " (v4.6.2-rc2 anamorph+mic) ===");
    crt = slurp(AAP_DIR "/hu.crt", &cn);
    key = slurp(AAP_DIR "/hu.key", &kn);
    if (!crt || !key) {
        free(crt); free(key);
        snprintf(g_result, sizeof g_result, "hu.crt/hu.key missing (put AAHU.CRT/AAHU.KEY on the USB stick and reinstall)");
        st("AA certificate missing");
        g_busy = 0;
        return 0;
    }
    pki.crt = crt; pki.crt_len = cn; pki.key = key; pki.key_len = kn; pki.origin = "hu.crt/hu.key";
    /* v2: up to 3 attempts per Connect. Car log v1: after a Disconnect the next session
       stopped at stage 0 in 2 of 3 cases ("USB bulk out timeout (phone not reading)" after
       a clean AOA switch, "no VERSION_RESPONSE" after V59), and the following Connect
       worked once. A failed early stage is now retried by itself; aa_usb_open() resets
       a left-over accessory (V62). */
    for (attempt = 0; attempt < 3; ++attempt) {
        if (attempt) {
            aa_usb_close();
            snprintf(m, sizeof m, "AA: retry %d/2 (USB reset)", attempt);
            st(m);
            sleep(2);
        } else st("Waiting for phone on USB...");
        /* 30 s instead of 120 s: a Connect without phone used to stay armed for two minutes
           and then connected by surprise when the phone was plugged in later. */
        if (aa_usb_open(lg, st, attempt ? 20 : 30, &t) != 0) {
            snprintf(g_result, sizeof g_result, "no Android Auto phone detected");
            st("No phone");
            break;
        }
        stage = aa_session(&t, &pki, lg, st, sum, sizeof sum);
        snprintf(g_result, sizeof g_result, "stage %d/7: %s", stage, sum);
        st(stage >= 7 ? "Session ended" : "Session ended with error");
        if (stage >= 3) break;      /* the phone answered: no blind retry */
        lg("V62 stage %d -> retry", stage);
    }
    aa_usb_close();
    free(crt); free(key);
    lg("RESULT %s", g_result);
    g_lthread = 0;
    lg_flush();
    g_busy = 0;
    return 0;
}

int cicaa_start(void)
{
    pthread_attr_t a;
    pthread_t t;
    if (g_busy) return 1;
    g_busy = 1;
    g_result[0] = 0;
    snprintf(g_status, sizeof g_status, "starting...");
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 512 * 1024);
    if (pthread_create(&t, &a, worker, 0) != 0) {
        g_busy = 0;
        snprintf(g_status, sizeof g_status, "error creating thread");
        return -1;
    }
    return 0;
}
const char *cicaa_status(void) { return g_status; }
const char *cicaa_result(void) { return g_result; }
int cicaa_busy(void) { return g_busy; }
