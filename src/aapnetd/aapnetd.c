/* aapnetd - v4.6-net maintenance link for the E61 CIC (QNX 6.3.2, SH4) over a USB-Ethernet
 * adapter (TRENDnet TU2-ET100, ASIX AX88772B/C 0b95:772b). See docs/NET.md.
 *
 *   aapnetd start     (plugin, once per boot) detach (procmgr_daemon), wait 20 s, then run
 *   aapnetd fg        same without detaching / without the start delay (manual tests)
 *   aapnetd version
 *   host build (-DAAPNET_HOST): aapnetd fg --base DIR --key FILE --addr A --port P
 *
 * 1. Network: loads AAP_NET_DRV (sha256 must equal the one compiled in) through the proven
 *    path "copy to /dev/shmem + mount -T io-net -o verbose=3", only when the adapter is seen on
 *    USB (usbdi insertion callback; if usbd_connect fails: timed retries with backoff), then
 *    "ifconfig enN 192.168.77.1 netmask 255.255.255.0 up". Only interfaces en2..en7 that
 *    exist are ever named in a command; en0/en1 (internal) never are.
 * 2. Server: TCP on 192.168.77.1:7700 only (never INADDR_ANY), one connection at a time,
 *    HMAC-SHA256 challenge-response with net.key, fixed command set (no shell except
 *    RUN-STAGED = staged/update.sh), every path confined to AAP_DIR.
 * 3. Cost when idle: one select() wake-up every 2 s, a few access() calls. No busy loops. */
#ifdef AAPNET_HOST
#define _GNU_SOURCE
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <dirent.h>
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#ifndef AAPNET_HOST
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <dirent.h>
#include <pthread.h>
#include <process.h>
#include <sched.h>
#include <sys/procmgr.h>
#include <sys/usbdi.h>
#endif
#include "aap_paths.h"
#include "sha256.h"

#ifndef AAPNET_DRV_SHA
#error "build with -DAAPNET_DRV_SHA=\"<sha256 of devn-asix-r1.so>\""
#endif

#define NETD_VERSION   "4.6-e61-net1"   /* v4.6.1: pinned, aapnetd unchanged since v4.6-net (byte-identical, no --force update) */
#define MAX_FILE       (8u << 20)          /* PUT/GET limit per file */
#define MAX_LINE       640
#define MAX_REPLY      (256u << 10)        /* LIST / STAT / LOG / RUN-STAGED output cap */
#define IO_TIMEOUT_MS  30000               /* any single read/write on the socket */
#define IDLE_TIMEOUT_MS 120000             /* no command for this long -> close */
#define AUTH_TIMEOUT_MS 10000
#define RUN_TIMEOUT_DEF 600
#define RUN_TIMEOUT_MAX 1800
#define LOG_CAP        (128u << 10)        /* aapnetd.log rotated to .1 above this */
#define LOG_PER_MIN    30                  /* lines per minute written to the HDD log */
#define RING_CAP       6144                /* RAM copy of the latest log lines (LOG command) */
#define AX_VID 0x0b95
#define AX_DID 0x772b

/* ------------------------------------------------------------------ configuration */
static struct {
    const char *base;      /* allowed directory (no trailing slash) */
    const char *keyfile;
    const char *addr;      /* bind address */
    int port;
    const char *logon, *logfile, *logdir;
    const char *stopfile;  /* RESTART-PLAYER touches it (cicaalive stops, the plugin restarts it) */
    const char *drv, *drv_shm, *pidfile;
    int host;              /* 1 = host test build: no network bring-up, no reboot */
} C = {
    AAP_DIR, AAP_NET_KEY, AAP_NET_IP, AAP_NET_PORT, AAP_LOGS_ON, AAP_NET_LOG, AAP_LOGDIR,
    AAP_STOP, AAP_NET_DRV, "/dev/shmem/devn-asix-r1.so", "/dev/shmem/aapnetd.pid", 0
};
static char g_key[129];
static unsigned g_keylen;
static long g_t0;
static int g_lfd = -1;

static long mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}
static void msleep(long ms)
{
    struct timespec t;
    t.tv_sec = ms / 1000; t.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}

/* ------------------------------------------------------------------ logging */
static char g_ring[RING_CAP];
static unsigned g_ring_len;
static long g_log_min = -1;
static int g_log_count, g_log_dropped;

static void ring_add(const char *s, unsigned n)
{
    if (n >= RING_CAP) { s += n - (RING_CAP - 1); n = RING_CAP - 1; }
    if (g_ring_len + n > RING_CAP) {
        unsigned drop = g_ring_len + n - RING_CAP;
        while (drop < g_ring_len && g_ring[drop - 1] != '\n') ++drop;   /* keep whole lines */
        memmove(g_ring, g_ring + drop, g_ring_len - drop);
        g_ring_len -= drop;
    }
    memcpy(g_ring + g_ring_len, s, n);
    g_ring_len += n;
}

static void log_hdd(const char *s, unsigned n)
{
    int fd;
    off_t sz;
    if (access(C.logon, F_OK) != 0) return;            /* logs.on convention: no file without it */
    mkdir(C.logdir, 0755);
    fd = open(C.logfile, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    sz = lseek(fd, 0, SEEK_END);
    if (sz > (off_t)LOG_CAP) {
        char old[256];
        close(fd);
        snprintf(old, sizeof old, "%s.1", C.logfile);
        rename(C.logfile, old);
        fd = open(C.logfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return;
    }
    if (write(fd, s, n) < 0) {}
    close(fd);
}

static void lg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void lg(const char *fmt, ...)
{
    char b[400];
    int n;
    long up = (mono_ms() - g_t0) / 1000, min = up / 60;
    va_list ap;
    n = snprintf(b, sizeof b, "[%6ld] ", up);
    va_start(ap, fmt);
    n += vsnprintf(b + n, sizeof b - (unsigned)n - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
    b[n++] = '\n'; b[n] = 0;
    ring_add(b, (unsigned)n);
    if (C.host) { fputs(b, stderr); }
    if (min != g_log_min) {
        if (g_log_dropped) {
            char d[64];
            int k = snprintf(d, sizeof d, "[%6ld] (%d log lines not written to the HDD)\n", up, g_log_dropped);
            log_hdd(d, (unsigned)k);
        }
        g_log_min = min; g_log_count = 0; g_log_dropped = 0;
    }
    if (++g_log_count > LOG_PER_MIN) { ++g_log_dropped; return; }
    log_hdd(b, (unsigned)n);
}

static void cloexec(int fd) { if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC); }

/* ------------------------------------------------------------------ child processes */
static const char *find_tool(const char *const *cand)
{
    for (; *cand; ++cand) if (access(*cand, X_OK) == 0) return *cand;
    return 0;
}
static const char *const T_SH[] = {"/bin/ksh", "/proc/boot/ksh", "/bin/sh", 0};
#ifndef AAPNET_HOST
static const char *const T_MOUNT[] = {"/bin/mount", "/proc/boot/mount", "/sbin/mount", 0};
static const char *const T_UMOUNT[] = {"/bin/umount", "/proc/boot/umount", "/sbin/umount", 0};
static const char *const T_IFCONFIG[] = {"/sbin/ifconfig", "/proc/boot/ifconfig", "/bin/ifconfig", "/usr/sbin/ifconfig", 0};
#endif

/* Runs argv[0] with stdin=/dev/null, stdout+stderr -> out (or /dev/null), waits at most
 * timeout_s (then SIGKILL). Returns the raw wait status, -1 = could not start, -2 = timeout. */
static int run_cmd(char *const argv[], const char *out, int timeout_s)
{
    int ofd, nfd, st = 0, pid;
    long end;
    ofd = open(out ? out : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    nfd = open("/dev/null", O_RDWR);
    if (ofd < 0 || nfd < 0) { if (ofd >= 0) close(ofd); if (nfd >= 0) close(nfd); return -1; }
#ifdef AAPNET_HOST
    pid = fork();
    if (pid == 0) {
        dup2(nfd, 0); dup2(ofd, 1); dup2(ofd, 2);
        execv(argv[0], argv);
        _exit(127);
    }
#else
    /* spawn() inherits fds 0-2: point them at the output for the child, then back at
     * /dev/null (procmgr_daemon left 0-2 on /dev/null; no other thread of ours writes them). */
    dup2(nfd, 0); dup2(ofd, 1); dup2(ofd, 2);
    pid = spawnv(P_NOWAIT, argv[0], argv);
    dup2(nfd, 1); dup2(nfd, 2);
#endif
    close(ofd); close(nfd);
    if (pid <= 0) return -1;
    end = mono_ms() + (long)timeout_s * 1000L;
    for (;;) {
        int r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return st;
        if (r < 0 && errno != EINTR) return -1;
        if (mono_ms() > end) {
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
            return -2;
        }
        msleep(100);
    }
}

static int exit_code(int st) { return st < 0 ? st : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (st & 0x7f); }

#ifndef AAPNET_HOST
/* first line of a small file (command output) into b, for the log */
static void head_of(const char *path, char *b, unsigned cap)
{
    int fd = open(path, O_RDONLY), n, i;
    b[0] = 0;
    if (fd < 0) return;
    n = (int)read(fd, b, cap - 1);
    close(fd);
    if (n < 0) n = 0;
    b[n] = 0;
    for (i = 0; i < n; ++i) if (b[i] == '\n' || b[i] == '\r' || b[i] == '\t') b[i] = ' ';
}
#endif

/* ------------------------------------------------------------------ files and paths */
static int is_link(const char *p)
{
    char b[8];
    return readlink(p, b, sizeof b) >= 0;
}
static int is_dir(const char *p)
{
    DIR *d = opendir(p);
    if (!d) return 0;
    closedir(d);
    return 1;
}
static int exists(const char *p) { return access(p, F_OK) == 0; }

/* Maps a client path (relative to base, or absolute under base) to an absolute path.
 * Allowed: [A-Za-z0-9._+-] components, no empty/"."/".." components, no component starting
 * with '.', at most 6 levels, 200 chars; no symlink anywhere on the way (base included).
 * mkdirs = create missing parent directories (PUT). want_dir: 1 = must be a dir, 0 = any.
 * Returns 0 or an error word. rel may be "" only with allow_base. */
static const char *path_resolve(const char *in, char *abs, unsigned cap, char *relout, int mkdirs, int allow_base)
{
    size_t bl = strlen(C.base), n;
    const char *p = in, *s;
    char tmp[512];
    int depth = 0;
    if (!in) return "path";
    if (p[0] == '/') {
        if (strncmp(p, C.base, bl) != 0 || (p[bl] != '/' && p[bl] != 0)) return "outside";
        p += bl;
        if (*p == '/') ++p;
    }
    n = strlen(p);
    if (n == 0 && !allow_base) return "empty";
    if (n > 200 || bl + 1 + n + 1 > cap || bl + n + 40 > sizeof tmp) return "length";
    for (s = p; *s; ++s) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-' || c == '+' || c == '/')) return "chars";
    }
    /* pass 1: syntax only (nothing is created for a path that is refused later) */
    for (s = p; *s;) {
        const char *e = strchr(s, '/');
        size_t k = e ? (size_t)(e - s) : strlen(s);
        if (k == 0) return "empty-component";
        if (s[0] == '.') return "dot-component";          /* also "." and ".." */
        if (++depth > 6) return "depth";
        s += k;
        if (e) { ++s; if (!*s) return "empty-component"; }   /* trailing slash */
    }
    /* pass 2: file system, component by component */
    if (is_link(C.base)) return "base-symlink";
    if (!is_dir(C.base)) return "no-base";
    memcpy(tmp, C.base, bl); tmp[bl] = 0;
    s = p;
    while (*s) {
        const char *e = strchr(s, '/');
        size_t k = e ? (size_t)(e - s) : strlen(s);
        size_t tl = strlen(tmp);
        tmp[tl] = '/'; memcpy(tmp + tl + 1, s, k); tmp[tl + 1 + k] = 0;
        if (is_link(tmp)) return "symlink";
        if (e) {                                             /* an intermediate directory */
            if (!exists(tmp)) {
                if (!mkdirs) return "no-such-dir";
                if (mkdir(tmp, 0755) != 0) return "mkdir";
                if (is_link(tmp)) return "symlink";
            }
            if (!is_dir(tmp)) return "not-dir";
            s = e + 1;
        } else s += k;
    }
    if (strlen(tmp) + 1 > cap) return "length";
    strcpy(abs, tmp);
    if (relout) strcpy(relout, p);
    return 0;
}

/* ------------------------------------------------------------------ connection I/O */
typedef struct {
    int fd;
    unsigned char buf[4096];
    unsigned pos, len;
    int dead;
} conn_t;

static int wait_fd(int fd, int wr, int ms)
{
    fd_set s;
    struct timeval tv;
    int r;
    if (fd < 0 || fd >= 32) return -1;                       /* our fd_set use is limited to fd < 32 */
    for (;;) {
        FD_ZERO(&s); FD_SET(fd, &s);
        tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
        r = select(fd + 1, wr ? 0 : &s, wr ? &s : 0, 0, &tv);
        if (r < 0 && errno == EINTR) continue;
        return r;                                            /* 1 ready, 0 timeout, -1 error */
    }
}

static int c_fill(conn_t *c, int ms)
{
    int r;
    if (c->dead) return -1;
    if (c->pos < c->len) return 1;
    if (wait_fd(c->fd, 0, ms) <= 0) { c->dead = 1; return -1; }
    r = (int)recv(c->fd, c->buf, sizeof c->buf, 0);
    if (r <= 0) { c->dead = 1; return -1; }
    c->pos = 0; c->len = (unsigned)r;
    return 1;
}
/* one line without "\n" (and "\r"); -1 = timeout/closed/too long */
static int c_line(conn_t *c, char *out, unsigned cap, int ms)
{
    unsigned n = 0;
    for (;;) {
        unsigned char ch;
        if (c_fill(c, ms) < 0) return -1;
        ch = c->buf[c->pos++];
        if (ch == '\n') break;
        if (n + 1 >= cap) { c->dead = 1; return -1; }
        out[n++] = (char)ch;
    }
    if (n && out[n - 1] == '\r') --n;
    out[n] = 0;
    return (int)n;
}
static int c_read(conn_t *c, void *dst, unsigned n, int ms)
{
    unsigned char *d = (unsigned char *)dst;
    while (n) {
        unsigned k;
        if (c_fill(c, ms) < 0) return -1;
        k = c->len - c->pos;
        if (k > n) k = n;
        memcpy(d, c->buf + c->pos, k);
        c->pos += k; d += k; n -= k;
    }
    return 0;
}
static int c_write(conn_t *c, const void *src, unsigned n)
{
    const char *p = (const char *)src;
    while (n && !c->dead) {
        int r;
        if (wait_fd(c->fd, 1, IO_TIMEOUT_MS) <= 0) { c->dead = 1; break; }
        r = (int)send(c->fd, p, n, 0);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; c->dead = 1; break; }
        p += r; n -= (unsigned)r;
    }
    return c->dead ? -1 : 0;
}
static int c_printf(conn_t *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static int c_printf(conn_t *c, const char *fmt, ...)
{
    char b[600];
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (n >= (int)sizeof b) n = (int)sizeof b - 1;
    return c_write(c, b, (unsigned)n);
}
/* "OK <len>\n" + data */
static void c_blob(conn_t *c, const char *data, unsigned n)
{
    if (n > MAX_REPLY) { data += n - MAX_REPLY; n = MAX_REPLY; }
    c_printf(c, "OK %u\n", n);
    c_write(c, data, n);
}

/* ------------------------------------------------------------------ small text buffer */
typedef struct { char *p; unsigned n, cap; int full; } tbuf;
static void tb_add(tbuf *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void tb_add(tbuf *t, const char *fmt, ...)
{
    va_list ap;
    int k;
    if (t->full || !t->p) return;
    va_start(ap, fmt);
    k = vsnprintf(t->p + t->n, t->cap - t->n, fmt, ap);
    va_end(ap);
    if (k < 0 || t->n + (unsigned)k >= t->cap) { t->full = 1; t->n = t->cap - 1; t->p[t->n] = 0; return; }
    t->n += (unsigned)k;
}

/* ------------------------------------------------------------------ hashing helpers */
static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int is_hex64(const char *s)
{
    int i;
    for (i = 0; i < 64; ++i) if (hexval((unsigned char)s[i]) < 0) return 0;
    return s[64] == 0;
}
static int ct_eq(const char *a, const char *b, unsigned n)
{
    unsigned i, d = 0;
    for (i = 0; i < n; ++i) d |= (unsigned)((a[i] | 0x20) ^ (b[i] | 0x20));
    return d == 0;
}
/* sha256 of a whole file (at most MAX_FILE + 1 bytes read) -> hex; returns size or -1 */
static long file_sha(const char *path, char hex[65])
{
    unsigned char b[4096], d[32];
    sha256_ctx s;
    long tot = 0;
    int fd = open(path, O_RDONLY), r;
    if (fd < 0) return -1;
    sha256_init(&s);
    while ((r = (int)read(fd, b, sizeof b)) > 0) {
        sha256_update(&s, b, (unsigned)r);
        tot += r;
        if (tot > (long)MAX_FILE) { close(fd); return -1; }
    }
    close(fd);
    if (r < 0) return -1;
    sha256_final(&s, d);
    sha256_hex(d, hex);
    return tot;
}

/* ------------------------------------------------------------------ USB presence (QNX) */
static int g_usb_ok;            /* usbd_connect worked: mount only when the adapter is seen */
#ifndef AAPNET_HOST
static pthread_mutex_t g_umx = PTHREAD_MUTEX_INITIALIZER;
static int g_ax_n, g_ax_gen, g_ax_removed;
static struct { unsigned char path, devno; } g_ax[4];
static struct usbd_connection *g_uconn;
static void u_ins(struct usbd_connection *c, usbd_device_instance_t *in)
{
    (void)c;
    if (in->ident.vendor != AX_VID || in->ident.device != AX_DID) return;
    pthread_mutex_lock(&g_umx);
    if (g_ax_n < 4) { g_ax[g_ax_n].path = in->path; g_ax[g_ax_n].devno = in->devno; ++g_ax_n; }
    ++g_ax_gen;
    pthread_mutex_unlock(&g_umx);
}
static void u_rem(struct usbd_connection *c, usbd_device_instance_t *in)
{
    int i, hit = 0;
    (void)c;
    pthread_mutex_lock(&g_umx);
    for (i = 0; i < g_ax_n; ++i)
        if (g_ax[i].path == in->path && g_ax[i].devno == in->devno) { g_ax[i] = g_ax[--g_ax_n]; --i; hit = 1; }
    if (hit) { ++g_ax_gen; g_ax_removed = 1; }
    pthread_mutex_unlock(&g_umx);
}
static void usb_init(void)
{
    static usbd_funcs_t funcs = {_USBDI_NFUNCS, u_ins, u_rem, 0};
    static usbd_device_ident_t any = {USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD,
                                      USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD};
    usbd_connect_parm_t cp;
    int rc;
    memset(&cp, 0, sizeof cp);
    cp.vusb = USB_VERSION; cp.vusbd = USBD_VERSION;
    cp.ident = &any; cp.funcs = &funcs; cp.connect_wait = USBD_CONNECT_WAIT;
    rc = usbd_connect(&cp, &g_uconn);
    g_usb_ok = rc == 0;
    lg("usbd_connect rc=%d (%s)", rc, g_usb_ok ? "adapter presence via USB callbacks" : "fallback: timed mount retries");
}
#endif

/* ------------------------------------------------------------------ network bring-up (QNX) */
static struct {
    int iface;          /* our enN (N >= 2) or -1 */
    int configured;     /* enN that got our IP, or -1 */
    int mounts, mount_fail, last_mount_rc, ifc_fail, bind_fail;
    long next_mount, next_ifc, next_bind, settle_until;
    int seen_gen, ax_present, removed_since, replug;
    int noif;           /* rc3: mounts that returned 0 without an interface, since the last USB insertion */
    int drv_state;      /* 0 unchecked, 1 ok, -1 missing/bad hash */
    char last_mount_out[160];
} N;

#ifndef AAPNET_HOST
static int iface_present(int n)
{
    char p[32];
    snprintf(p, sizeof p, "/dev/io-net/en%d", n);
    return exists(p);
}
static int our_iface(void)
{
    int n;
    for (n = 2; n <= 7; ++n) if (iface_present(n)) return n;   /* en0/en1 = CIC internal, never ours */
    return -1;
}
#endif
#ifndef AAPNET_HOST
static long backoff_s(int k)    /* 10 s x6, 60 s x6, then 300 s */
{
    return k <= 6 ? 10 : k <= 12 ? 60 : 300;
}
#endif
static void close_listener(void)
{
    if (g_lfd >= 0) { close(g_lfd); g_lfd = -1; lg("listener closed"); }
}
static int open_listener(void)
{
    struct sockaddr_in a;
    int fd, one = 1;
    memset(&a, 0, sizeof a);
#ifndef AAPNET_HOST
    a.sin_len = sizeof a;
#endif
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)C.port);
    if (!inet_aton(C.addr, &a.sin_addr) || a.sin_addr.s_addr == 0) { lg("bad bind address %s", C.addr); return -1; }
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { lg("socket errno=%d", errno); return -1; }
    cloexec(fd);
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) != 0) lg("SO_REUSEADDR errno=%d (ignored)", errno);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) { int e = errno; close(fd); errno = e; return -1; }
    if (listen(fd, 1) != 0) { int e = errno; close(fd); errno = e; return -1; }
    if (fd >= 32) { lg("listener fd %d >= 32", fd); close(fd); return -1; }
    g_lfd = fd;
    lg("listening on %s:%d", C.addr, C.port);
    return 0;
}

#ifndef AAPNET_HOST
/* devn-asix-r1.so on the HDD must have the compiled-in hash; copy it to /dev/shmem once */
static int drv_prepare(void)
{
    char h[65], hs[65];
    long n = file_sha(C.drv, h);
    if (n <= 0 || strcmp(h, AAPNET_DRV_SHA) != 0) {
        if (N.drv_state != -1) lg("driver %s %s: not loading it", C.drv, n <= 0 ? "missing" : "has a wrong sha256");
        N.drv_state = -1;
        return -1;
    }
    N.drv_state = 1;
    if (file_sha(C.drv_shm, hs) == n && strcmp(hs, h) == 0) return 0;
    {
        unsigned char b[4096];
        int in = open(C.drv, O_RDONLY), out, r, ok = 1;
        if (in < 0) return -1;
        out = open(C.drv_shm, O_WRONLY | O_CREAT | O_TRUNC, 0644);   /* proven: "cat X > /dev/shmem/x.so" */
        if (out < 0) { close(in); lg("cannot write %s errno=%d", C.drv_shm, errno); return -1; }
        while ((r = (int)read(in, b, sizeof b)) > 0) if (write(out, b, (unsigned)r) != r) { ok = 0; break; }
        if (r < 0) ok = 0;
        close(in); close(out);
        if (!ok || file_sha(C.drv_shm, hs) != n || strcmp(hs, h) != 0) { lg("copy to %s failed", C.drv_shm); unlink(C.drv_shm); return -1; }
    }
    lg("driver copied to %s (%ld bytes, sha256 ok)", C.drv_shm, n);
    return 0;
}

static int do_mount(void)
{
    const char *m = find_tool(T_MOUNT);
    char *argv[7];
    int st, rc, i, quiet;
    if (!m) { lg("no mount tool"); N.mount_fail = 13; return -1; }
    if (drv_prepare() != 0) { N.mount_fail = 13; return -1; }   /* -> next try in 300 s */
    argv[0] = (char *)m; argv[1] = (char *)"-T"; argv[2] = (char *)"io-net";
    argv[3] = (char *)"-o"; argv[4] = (char *)"verbose=3"; argv[5] = (char *)C.drv_shm; argv[6] = 0;
    ++N.mounts;
    st = run_cmd(argv, "/dev/shmem/aapnetd.out", 30);
    rc = exit_code(st);
    N.last_mount_rc = rc;
    head_of("/dev/shmem/aapnetd.out", N.last_mount_out, sizeof N.last_mount_out);
    quiet = N.mount_fail >= 3 && (N.mount_fail % 10) != 0;
    if (rc == 0) {
        for (i = 0; i < 50 && our_iface() < 0; ++i) msleep(100);
        if (our_iface() >= 0) {
            lg("mount ok -> en%d (attempt %d)", our_iface(), N.mounts);
            N.mount_fail = 0;
            return 0;
        }
        ++N.noif;
        lg("mount rc=0 but no new en2..en7 interface (%s), %d time(s)", N.last_mount_out, N.noif);
    } else if (!quiet) {
        lg("mount rc=%d (%s) attempt %d", rc, N.last_mount_out, N.mounts);
    }
    ++N.mount_fail;
    return -1;
}

static int do_ifconfig(int n)
{
    const char *t = find_tool(T_IFCONFIG);
    char ifn[8], out[160];
    char *argv[7];
    int rc;
    if (n < 2 || n > 7) return -1;                           /* never en0/en1 */
    if (!t) { lg("no ifconfig tool"); return -1; }
    snprintf(ifn, sizeof ifn, "en%d", n);
    argv[0] = (char *)t; argv[1] = ifn; argv[2] = (char *)AAP_NET_IP; argv[3] = (char *)"netmask";
    argv[4] = (char *)AAP_NET_MASK; argv[5] = (char *)"up"; argv[6] = 0;
    rc = exit_code(run_cmd(argv, "/dev/shmem/aapnetd.out", 20));
    head_of("/dev/shmem/aapnetd.out", out, sizeof out);
    lg("ifconfig %s %s rc=%d %s", ifn, AAP_NET_IP, rc, out);
    return rc == 0 ? 0 : -1;
}

static void do_umount(int n)
{
    const char *t = find_tool(T_UMOUNT);
    char dev[32];
    char *argv[3];
    int rc;
    if (n < 2 || n > 7 || !t) return;                        /* never en0/en1 */
    snprintf(dev, sizeof dev, "/dev/io-net/en%d", n);
    argv[0] = (char *)t; argv[1] = dev; argv[2] = 0;
    rc = exit_code(run_cmd(argv, "/dev/shmem/aapnetd.out", 20));
    lg("umount %s rc=%d", dev, rc);
}

static void net_tick(long now)
{
    int ifc = our_iface();
    if (g_usb_ok) {
        int gen, present, removed;
        pthread_mutex_lock(&g_umx);
        gen = g_ax_gen; present = g_ax_n > 0; removed = g_ax_removed; g_ax_removed = 0;
        pthread_mutex_unlock(&g_umx);
        N.ax_present = present;
        if (removed && ifc >= 0) N.removed_since = 1;
        if (gen != N.seen_gen) {
            N.seen_gen = gen;
            if (present) {
                lg("adapter %04x:%04x on USB", AX_VID, AX_DID);
                N.settle_until = now + 6000;                 /* let it enumerate / the driver re-attach */
                N.mount_fail = 0; N.next_mount = 0; N.noif = 0;
                if (N.removed_since) N.replug = 1;
            } else lg("adapter removed from USB");
        }
    } else N.ax_present = -1;
    if (now < N.settle_until) return;
    if (N.replug) {
        N.replug = 0; N.removed_since = 0;
        if (ifc >= 0) {             /* re-plugged while our interface stayed: reload it once */
            lg("adapter re-plugged while en%d stayed: reload", ifc);
            close_listener();
            do_umount(ifc);
            msleep(2000);
            ifc = our_iface();
            N.configured = -1;
        }
    }
    if (ifc < 0) {
        if (N.iface >= 0) { lg("en%d gone", N.iface); close_listener(); N.iface = -1; N.configured = -1; }
        /* rc3: a mount with rc 0 leaves a driver instance inside io-net (which also serves the
         * internal en0) even when no interface appears; at most 2 of those per USB insertion
         * (per boot in the no-callback fallback), never an endless stack of instances. */
        if (N.noif >= 2) {
            if (N.noif == 2) { lg("2 mounts without an interface: no more mounts until the adapter is re-plugged"); N.noif = 3; }
        } else if ((g_usb_ok ? N.ax_present > 0 : 1) && now >= N.next_mount) {
            if (do_mount() == 0) ifc = our_iface();
            N.next_mount = mono_ms() + backoff_s(N.mount_fail ? N.mount_fail : 1) * 1000L;
        }
        if (ifc < 0) return;
    }
    if (ifc != N.iface) {
        lg("our interface: en%d", ifc);
        N.iface = ifc; N.configured = -1; N.ifc_fail = 0; N.next_ifc = 0;
        close_listener();
    }
    if (N.configured != ifc) {
        if (now < N.next_ifc) return;
        if (do_ifconfig(ifc) == 0) { N.configured = ifc; N.ifc_fail = 0; N.bind_fail = 0; N.next_bind = 0; }
        else { ++N.ifc_fail; N.next_ifc = now + backoff_s(N.ifc_fail) * 1000L; return; }
    }
    if (g_lfd < 0 && now >= N.next_bind) {
        if (open_listener() != 0) {
            ++N.bind_fail;
            if (N.bind_fail <= 3 || N.bind_fail % 10 == 0) lg("bind %s:%d errno=%d (try %d)", C.addr, C.port, errno, N.bind_fail);
            N.next_bind = now + backoff_s(N.bind_fail) * 1000L;
            if (N.bind_fail % 3 == 0) N.configured = -1;     /* address lost? set it again */
        }
    }
}
#endif

/* ------------------------------------------------------------------ commands */
static int g_reboot_req;

static void cmd_stat(conn_t *c)
{
    char b[4096];
    tbuf t = {b, 0, sizeof b, 0};
    long up = (mono_ms() - g_t0) / 1000;
    char ks[65];
    unsigned char d[32];
    sha256_ctx s;
    sha256_init(&s); sha256_update(&s, g_key, g_keylen); sha256_final(&s, d); sha256_hex(d, ks);
    tb_add(&t, "version %s\npid %d\nuid %d\nuptime_s %ld\n", NETD_VERSION, (int)getpid(), (int)getuid(), up);
#ifndef AAPNET_HOST
    tb_add(&t, "prio %d\n", getprio(0));
#endif
    tb_add(&t, "key_id %.8s\nbase %s\nlisten %s:%d\n", ks, C.base, C.addr, C.port);
    tb_add(&t, "iface %s%d\nconfigured %d\n", N.iface >= 0 ? "en" : "none", N.iface >= 0 ? N.iface : 0, N.configured);
    tb_add(&t, "usb_callbacks %d\nadapter_on_usb %d\n", g_usb_ok, N.ax_present);
    tb_add(&t, "mounts %d\nmount_fail %d\nmount_noif %d\nlast_mount_rc %d\nlast_mount_out %s\n", N.mounts, N.mount_fail, N.noif, N.last_mount_rc, N.last_mount_out);
    tb_add(&t, "driver_hash_ok %d\nlogs_on %d\n", N.drv_state, exists(C.logon));
    {
        char p[300];
        snprintf(p, sizeof p, "%s/cicaalive", C.base);
        tb_add(&t, "cicaalive_installed %d\n", exists(p));
        snprintf(p, sizeof p, "%s/staged/update.sh", C.base);
        tb_add(&t, "staged_update %d\n", exists(p));
    }
    c_blob(c, t.p, t.n);
}

static void list_walk(tbuf *t, const char *abs, const char *rel, int depth, int *count)
{
    DIR *d;
    struct dirent *e;
    if (depth > 6 || *count > 3000) return;
    d = opendir(abs);
    if (!d) return;
    while ((e = readdir(d)) != 0 && !t->full) {
        char a[600], r[600];
        const char *nm = e->d_name;
        size_t nl = strlen(nm);
        struct stat st;
        if (!strcmp(nm, ".") || !strcmp(nm, "..")) continue;
#ifndef AAPNET_HOST
        if (e->d_namelen != (int)nl) { tb_add(t, "? 0 0 %s/<dirent namelen %d != %d>\n", rel, e->d_namelen, (int)nl); continue; }
#endif
        if (strlen(abs) + nl + 2 > sizeof a || strlen(rel) + nl + 2 > sizeof r) continue;
        snprintf(a, sizeof a, "%s/%s", abs, nm);
        if (rel[0]) snprintf(r, sizeof r, "%s/%s", rel, nm); else snprintf(r, sizeof r, "%s", nm);
        ++*count;
        if (is_link(a)) { tb_add(t, "l 0 0 %s\n", r); continue; }
        if (is_dir(a)) { tb_add(t, "d 0 0 %s/\n", r); list_walk(t, a, r, depth + 1, count); continue; }
        memset(&st, 0, sizeof st);
        if (stat(a, &st) == 0) tb_add(t, "f %ld %ld %s\n", (long)st.st_size, (long)st.st_mtime, r);
        else tb_add(t, "f -1 0 %s\n", r);
    }
    closedir(d);
}

static void cmd_list(conn_t *c, const char *arg)
{
    char abs[512], rel[512];
    const char *err = path_resolve(arg ? arg : "", abs, sizeof abs, rel, 0, 1);
    tbuf t;
    int count = 0;
    if (err) { c_printf(c, "ERR path %s\n", err); return; }
    if (!is_dir(abs)) { c_printf(c, "ERR not-dir\n"); return; }
    t.p = (char *)malloc(MAX_REPLY); t.n = 0; t.cap = MAX_REPLY; t.full = 0;
    if (!t.p) { c_printf(c, "ERR nomem\n"); return; }
    t.p[0] = 0;
    list_walk(&t, abs, rel, 0, &count);
    if (t.full) tb_add(&t, "...truncated\n");
    c_blob(c, t.p, t.n);
    free(t.p);
}

static void cmd_get(conn_t *c, const char *arg)
{
    char abs[512], hex[65];
    unsigned char b[4096], d[32];
    const char *err = path_resolve(arg, abs, sizeof abs, 0, 0, 0);
    sha256_ctx s;
    off_t sz;
    unsigned left;
    int fd;
    if (err) { c_printf(c, "ERR path %s\n", err); return; }
    if (is_dir(abs)) { c_printf(c, "ERR is-dir\n"); return; }
    fd = open(abs, O_RDONLY);
    if (fd < 0) { c_printf(c, "ERR open %d\n", errno); return; }
    sz = lseek(fd, 0, SEEK_END);
    if (sz < 0 || sz > (off_t)MAX_FILE) { close(fd); c_printf(c, "ERR size %ld\n", (long)sz); return; }
    lseek(fd, 0, SEEK_SET);
    /* the length is fixed now; the hash of exactly the bytes sent follows them (log files grow) */
    c_printf(c, "OK %ld\n", (long)sz);
    sha256_init(&s);
    left = (unsigned)sz;
    while (left && !c->dead) {
        unsigned k = left < sizeof b ? left : sizeof b;
        int r = (int)read(fd, b, k);
        if (r <= 0) { c->dead = 1; lg("GET %s: short read, connection dropped", abs); break; }
        sha256_update(&s, b, (unsigned)r);
        c_write(c, b, (unsigned)r);
        left -= (unsigned)r;
    }
    close(fd);
    if (c->dead) return;
    sha256_final(&s, d); sha256_hex(d, hex);
    c_printf(c, "SHA %s\n", hex);
}

static mode_t mode_for(const char *rel)
{
    const char *nm = strrchr(rel, '/');
    size_t n;
    nm = nm ? nm + 1 : rel;
    n = strlen(nm);
    if (!strcmp(nm, "hu.key") || !strcmp(nm, "hu.crt")) return 0600;
    if (!strcmp(nm, "aapnetd") || !strcmp(nm, "cicaalive") || !strcmp(nm, "dspload") ||
        (n > 3 && !strcmp(nm + n - 3, ".sh"))) return 0755;
    return 0644;
}

static void cmd_put(conn_t *c, char *args)
{
    char abs[512], rel[512], tmp[560], hex[65], got[65], *path, *slen, *sha, *end;
    unsigned char b[4096], d[32];
    unsigned long len;
    unsigned left;
    sha256_ctx s;
    const char *err, *base;
    int fd, werr = 0;
    path = strtok(args, " "); slen = strtok(0, " "); sha = strtok(0, " ");
    if (!path || !slen || !sha || strtok(0, " ")) { c_printf(c, "ERR usage PUT <path> <len> <sha256>\n"); return; }
    len = strtoul(slen, &end, 10);
    if (*end || !slen[0] || len > MAX_FILE) { c_printf(c, "ERR size (max %u)\n", MAX_FILE); return; }
    if (!is_hex64(sha)) { c_printf(c, "ERR sha256\n"); return; }
    err = path_resolve(path, abs, sizeof abs, rel, 1, 0);
    if (err) { c_printf(c, "ERR path %s\n", err); return; }
    if (!strcmp(rel, "net.key")) { c_printf(c, "ERR protected net.key (change it with a stick)\n"); return; }
    if (is_dir(abs)) { c_printf(c, "ERR is-dir\n"); return; }
    base = strrchr(abs, '/');
    snprintf(tmp, sizeof tmp, "%.*s/.%s.aapnet-tmp", (int)(base - abs), abs, base + 1);
    unlink(tmp);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) { c_printf(c, "ERR create %d\n", errno); return; }
    if (c_printf(c, "GO\n") != 0) { close(fd); unlink(tmp); return; }
    sha256_init(&s);
    left = (unsigned)len;
    while (left) {
        unsigned k = left < sizeof b ? left : sizeof b;
        if (c_read(c, b, k, IO_TIMEOUT_MS) != 0) break;
        sha256_update(&s, b, k);
        if (!werr && write(fd, b, k) != (int)k) werr = errno ? errno : EIO;
        left -= k;
    }
    if (fsync(fd) != 0 && !werr) werr = errno;
    if (close(fd) != 0 && !werr) werr = errno;
    if (left) { unlink(tmp); lg("PUT %s: connection lost", rel); return; }
    sha256_final(&s, d); sha256_hex(d, hex);
    if (!ct_eq(hex, sha, 64)) { unlink(tmp); c_printf(c, "ERR hash-mismatch %s\n", hex); lg("PUT %s: hash mismatch", rel); return; }
    if (werr) { unlink(tmp); c_printf(c, "ERR write %d\n", werr); lg("PUT %s: write error %d", rel, werr); return; }
    if (file_sha(tmp, got) != (long)len || strcmp(got, hex) != 0) { unlink(tmp); c_printf(c, "ERR readback\n"); lg("PUT %s: read-back mismatch", rel); return; }
    chmod(tmp, mode_for(rel));
    if (rename(tmp, abs) != 0) { int e = errno; unlink(tmp); c_printf(c, "ERR rename %d\n", e); return; }
    sync();
    lg("PUT %s %lu bytes sha256 %.16s", rel, len, hex);
    c_printf(c, "OK %s\n", hex);
}

static void cmd_restart_player(conn_t *c)
{
    int fd = open(C.stopfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { c_printf(c, "ERR %s %d\n", C.stopfile, errno); return; }
    close(fd);
    lg("RESTART-PLAYER: %s created", C.stopfile);
    c_printf(c, "OK cicaalive asked to stop; the plugin starts the display again (if AA is on screen)\n");
}

static void cmd_run_staged(conn_t *c, const char *arg)
{
    char sdir[300], script[340], out[340];
    const char *sh = find_tool(T_SH);
    char *argv[4];
    int st, timeout = RUN_TIMEOUT_DEF, fd;
    long t0;
    if (arg && *arg) {
        timeout = atoi(arg);
        if (timeout < 5) timeout = 5;
        if (timeout > RUN_TIMEOUT_MAX) timeout = RUN_TIMEOUT_MAX;
    }
    snprintf(sdir, sizeof sdir, "%s/staged", C.base);
    snprintf(script, sizeof script, "%s/update.sh", sdir);
    snprintf(out, sizeof out, "%s/update.log", sdir);
    if (is_link(C.base) || is_link(sdir) || is_link(script) || !exists(script)) { c_printf(c, "ERR no staged/update.sh\n"); return; }
    if (!sh) { c_printf(c, "ERR no shell\n"); return; }
    argv[0] = (char *)sh; argv[1] = script; argv[2] = sdir; argv[3] = 0;
    lg("RUN-STAGED %s %s (timeout %d s)", sh, script, timeout);
    t0 = mono_ms();
    st = run_cmd(argv, out, timeout);
    lg("RUN-STAGED done status=%d rc=%d in %ld ms", st, exit_code(st), mono_ms() - t0);
    fd = open(out, O_RDONLY);
    {
        char *b = (char *)malloc(MAX_REPLY);
        int n = 0;
        off_t sz = fd >= 0 ? lseek(fd, 0, SEEK_END) : 0;
        if (b && fd >= 0) {
            off_t from = sz > (off_t)MAX_REPLY ? sz - (off_t)MAX_REPLY : 0;
            lseek(fd, from, SEEK_SET);
            n = (int)read(fd, b, MAX_REPLY);
            if (n < 0) n = 0;
        }
        if (fd >= 0) close(fd);
        c_printf(c, "RC %d %d\n", exit_code(st), st);
        c_blob(c, b ? b : "", (unsigned)n);
        free(b);
    }
}

static void session(int fd)
{
    static conn_t cn;
    conn_t *c = &cn;
    char line[MAX_LINE], nonce[33], want[65];
    unsigned char d[32], seed[64];
    static unsigned long ctr;
    static int auth_fail;
    sha256_ctx s;
    long t;
    memset(c, 0, sizeof *c);
    c->fd = fd;
    /* nonce: only has to be unique (the key never leaves the hosts); time + counter + key */
    t = mono_ms();
    sha256_init(&s);
    snprintf((char *)seed, sizeof seed, "%ld %lu %d %ld", t, ++ctr, (int)getpid(), (long)time(0));
    sha256_update(&s, seed, strlen((char *)seed));
    sha256_update(&s, g_key, g_keylen);
    sha256_update(&s, g_ring, g_ring_len < 256 ? g_ring_len : 256);
    sha256_final(&s, d);
    sha256_hex(d, want);
    memcpy(nonce, want, 32); nonce[32] = 0;
    c_printf(c, "AAPNET1 %s %s\n", NETD_VERSION, nonce);
    if (c_line(c, line, sizeof line, AUTH_TIMEOUT_MS) < 0) return;
    {
        char msg[48];
        snprintf(msg, sizeof msg, "AAPNET1 %s", nonce);
        hmac_sha256(g_key, g_keylen, msg, strlen(msg), d);
        sha256_hex(d, want);
    }
    if (strncmp(line, "AUTH ", 5) != 0 || strlen(line + 5) != 64 || !ct_eq(line + 5, want, 64)) {
        ++auth_fail;
        lg("auth failed (%d in a row)", auth_fail);
        msleep(auth_fail > 3 ? 10000 : 2000);
        c_printf(c, "ERR auth\n");
        return;
    }
    auth_fail = 0;
    c_printf(c, "OK\n");
    lg("client authenticated");
    while (!c->dead) {
        char *cmd, *arg;
        if (c_line(c, line, sizeof line, IDLE_TIMEOUT_MS) < 0) break;
        cmd = line;
        arg = strchr(line, ' ');
        if (arg) { *arg++ = 0; while (*arg == ' ') ++arg; }
        if (!strcmp(cmd, "STAT")) cmd_stat(c);
        else if (!strcmp(cmd, "LIST")) cmd_list(c, arg);
        else if (!strcmp(cmd, "GET")) cmd_get(c, arg);
        else if (!strcmp(cmd, "PUT")) cmd_put(c, arg ? arg : (char *)"");
        else if (!strcmp(cmd, "LOG")) c_blob(c, g_ring, g_ring_len);
        else if (!strcmp(cmd, "RESTART-PLAYER")) cmd_restart_player(c);
        else if (!strcmp(cmd, "RUN-STAGED")) cmd_run_staged(c, arg);
        else if (!strcmp(cmd, "REBOOT")) {
            if (!arg || strcmp(arg, "YES") != 0) { c_printf(c, "ERR say REBOOT YES\n"); continue; }
            c_printf(c, "OK rebooting (dspload sysreboot)\n");
            g_reboot_req = 1;
            break;
        }
        else if (!strcmp(cmd, "QUIT")) { c_printf(c, "OK bye\n"); break; }
        else c_printf(c, "ERR unknown command\n");
    }
}

static void do_reboot(void)
{
    char p[300];
    char *argv[3];
    g_reboot_req = 0;
    snprintf(p, sizeof p, "%s/dspload", C.base);
    lg("REBOOT requested -> %s sysreboot", p);
    if (C.host) {   /* host test: leave a marker instead */
        char m[320];
        int fd;
        snprintf(m, sizeof m, "%s/REBOOT.host", C.base);
        fd = open(m, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        return;
    }
    if (is_link(p) || access(p, X_OK) != 0) { lg("no dspload: reboot not possible"); return; }
    argv[0] = p; argv[1] = (char *)"sysreboot"; argv[2] = 0;
    run_cmd(argv, 0, 60);
}

/* ------------------------------------------------------------------ start-up */
static int load_key(void)
{
    char b[200];
    int fd = open(C.keyfile, O_RDONLY), n, i;
    if (fd < 0) return -1;
    n = (int)read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return -1;
    b[n] = 0;
    for (i = 0; i < n && hexval((unsigned char)b[i]) >= 0 && i < 128; ++i) g_key[i] = b[i];
    g_key[i] = 0;
    g_keylen = (unsigned)i;
    return i >= 32 ? 0 : -1;
}

#ifndef AAPNET_HOST
/* Only one aapnetd per boot: /dev/shmem/aapnetd.pid (RAM, gone after a reboot) */
static int another_running(void)
{
    char b[32], p[48], exe[256];
    int fd = open(C.pidfile, O_RDONLY), n, pid;
    if (fd >= 0) {
        n = (int)read(fd, b, sizeof b - 1);
        close(fd);
        b[n > 0 ? n : 0] = 0;
        pid = atoi(b);
        if (pid > 0 && pid != getpid() && kill(pid, 0) == 0) {
            snprintf(p, sizeof p, "/proc/%d/exefile", pid);
            fd = open(p, O_RDONLY);
            if (fd < 0) return 1;                    /* alive, cannot tell what it is: assume us */
            n = (int)read(fd, exe, sizeof exe - 1);
            close(fd);
            exe[n > 0 ? n : 0] = 0;
            if (strstr(exe, "aapnetd")) return 1;
        }
    }
    fd = open(C.pidfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { n = snprintf(b, sizeof b, "%d\n", (int)getpid()); if (write(fd, b, (unsigned)n) < 0) {} close(fd); }
    return 0;
}
#endif

int main(int argc, char **argv)
{
    int fg = 0, delay = 20, i;
    g_t0 = mono_ms();
    memset(&N, 0, sizeof N);
    N.iface = -1; N.configured = -1;
    if (argc >= 2 && !strcmp(argv[1], "version")) { printf("aapnetd %s drv %s\n", NETD_VERSION, AAPNET_DRV_SHA); return 0; }
    if (argc < 2 || (strcmp(argv[1], "start") && strcmp(argv[1], "fg"))) {
        printf("usage: aapnetd start|fg|version\n");
        return 1;
    }
    fg = !strcmp(argv[1], "fg");
    if (fg) delay = 0;
#ifdef AAPNET_HOST
    C.host = 1;
    for (i = 2; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--base")) C.base = argv[i + 1];
        else if (!strcmp(argv[i], "--key")) C.keyfile = argv[i + 1];
        else if (!strcmp(argv[i], "--addr")) C.addr = argv[i + 1];
        else if (!strcmp(argv[i], "--port")) C.port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--stop")) C.stopfile = argv[i + 1];
        else if (!strcmp(argv[i], "--logon")) C.logon = argv[i + 1];
        else if (!strcmp(argv[i], "--logfile")) C.logfile = argv[i + 1];
        else if (!strcmp(argv[i], "--logdir")) C.logdir = argv[i + 1];
    }
    (void)delay;
#else
    (void)i;
    /* HmiMain's descriptors (its TCP listener on 7331, the console, flash files) must not
     * stay open in a process that lives all day: close everything first. */
    for (i = 3; i < 256; ++i) close(i);
    if (!fg) {
        if (procmgr_daemon(0, 0) < 0) {          /* fds 0-2 -> /dev/null, cwd /, detached */
            int nfd = open("/dev/null", O_RDWR);
            if (nfd >= 0) { dup2(nfd, 0); dup2(nfd, 1); dup2(nfd, 2); if (nfd > 2) close(nfd); }
        }
    }
    umask(022);
    if (another_running()) return 0;
    {   /* below HmiMain (10..12) and below cicaalive */
        int p = getprio(0);
        if (p > 8) setprio(0, 8);
    }
    setenv("PATH", "/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/bin:/proc/boot", 1);
#endif
    signal(SIGPIPE, SIG_IGN);
    if (load_key() != 0) { lg("aapnetd %s: no valid key in %s, not serving", NETD_VERSION, C.keyfile); return 2; }
    lg("aapnetd %s start pid=%d uid=%d mode=%s", NETD_VERSION, (int)getpid(), (int)getuid(), argv[1]);
#ifdef AAPNET_HOST
    if (open_listener() != 0) { lg("bind errno=%d", errno); return 3; }
#else
    if (delay) msleep(delay * 1000L);         /* let the CIC finish booting before io-net/io-usb work */
    usb_init();
    N.next_mount = 0;
#endif
    for (;;) {
#ifndef AAPNET_HOST
        net_tick(mono_ms());
#endif
        if (g_lfd >= 0) {
            int r = wait_fd(g_lfd, 0, 2000);
            if (r > 0) {
                int cfd = accept(g_lfd, 0, 0);
                if (cfd >= 0) {
                    cloexec(cfd);
                    if (cfd >= 32) { lg("client fd %d >= 32: refused", cfd); close(cfd); }
                    else { session(cfd); shutdown(cfd, SHUT_RDWR); close(cfd); }
                    if (g_reboot_req) do_reboot();
                } else msleep(200);              /* rc3: a failing accept() must not spin */
            } else if (r < 0) {
                lg("select on listener errno=%d: reopening", errno);
                close_listener();
#ifdef AAPNET_HOST
                msleep(1000);
                open_listener();
#endif
            }
        } else msleep(2000);
    }
    return 0;
}
