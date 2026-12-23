/* cicaa_probe - SAFE on-car check for the open-toolchain build (no USB, no DSP, no writes).
 *
 *   cicaa_probe [path/to/libcicaa.so]        output: stdout only; exit 0 = all checks passed
 *
 * Part 1 checks at run time the hand-written QNX header values the C components rely on
 * (clock ids, struct stat, static mutex/cond initializers, pthread_attr, SA_SIGINFO/siginfo,
 * mmap flags, errno, stdio/double formatting). Everything is process-local: an anonymous private
 * mapping, a SIGUSR1 sent to itself, threads that exit; files are only opened read-only.
 * Part 2 dlopen()s libcicaa.so (DT_NEEDED libusbdi.so.2 + libc.so.2 get loaded; nothing in it runs
 * except its _init) and calls only: cicaa_status/cicaa_busy/cicaa_result (return static strings)
 * and the mbed TLS self tests (pure computation). cicaa_start/cicaa_input/cicaa_entropy are NOT called. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/mman.h>

static int fails;
#define CHECK(c, ...) do { int _ok = (c); printf("%s ", _ok ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!_ok) fails++; } while (0)

static pthread_mutex_t smx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t scv = PTHREAD_COND_INITIALIZER;
static volatile int flag, sig_no, sig_code, sig_seen;

static void on_usr1(int s, siginfo_t *si, void *ctx) { (void)ctx; sig_seen = s; if (si) { sig_no = si->si_signo; sig_code = si->si_code; } }
static void *thr(void *a)
{
    char big[200 * 1024];               /* needs the 512 KB stack set through pthread_attr_t */
    memset(big, 1, sizeof big);
    pthread_mutex_lock(&smx); flag = (int)(long)a + big[1000]; pthread_cond_broadcast(&scv); pthread_mutex_unlock(&smx);
    return (void *)0x1234;
}
static double ms(const struct timespec *a, const struct timespec *b)
{ return (b->tv_sec - a->tv_sec) * 1000.0 + (b->tv_nsec - a->tv_nsec) / 1e6; }

int main(int argc, char **argv)
{
    const char *lib = argc > 1 ? argv[1] : "/mnt/hbdebug/aap/libcicaa.so";
    struct timespec r0, m0, m1, ts, sl = {0, 50000000};
    struct stat st; int fd, rc; long n; void *p; double d;
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("cicaa_probe (open toolchain) pid=%d\n", getpid());
    /* stdio / ABI */
    { char b[64]; d = 3.25; snprintf(b, sizeof b, "%.2f %lld %u", d, 1234567890123LL, 42u);
      CHECK(!strcmp(b, "3.25 1234567890123 42"), "printf double/long long: '%s'", b); }
    /* clocks */
    CHECK(clock_gettime(CLOCK_REALTIME, &r0) == 0, "CLOCK_REALTIME=0 sec=%ld", (long)r0.tv_sec);
    rc = clock_gettime(CLOCK_MONOTONIC, &m0); nanosleep(&sl, 0); clock_gettime(CLOCK_MONOTONIC, &m1);
    CHECK(rc == 0 && ms(&m0, &m1) >= 45 && ms(&m0, &m1) < 500, "CLOCK_MONOTONIC=2 rc=%d 50ms sleep -> %.1f ms", rc, ms(&m0, &m1));
    /* errno */
    fd = open("/nonexistent/cicaa_probe", O_RDONLY);
    CHECK(fd < 0 && errno == ENOENT, "errno ENOENT=2 (got %d)", errno);
    /* struct stat */
    fd = open(argv[0], O_RDONLY); n = fd >= 0 ? lseek(fd, 0, SEEK_END) : -1; if (fd >= 0) close(fd);
    memset(&st, 0xa5, sizeof st);
    rc = stat(argv[0], &st);
    CHECK(rc == 0 && st.st_size == n && st.st_size_hi == 0 && S_ISREG(st.st_mode), "struct stat: st_size=%ld lseek=%ld mode=%o", (long)st.st_size, n, (unsigned)st.st_mode);
    CHECK(access(argv[0], F_OK) == 0, "access F_OK");
    /* static cond/mutex initializers + timedwait */
    pthread_mutex_lock(&smx);
    clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 100000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    clock_gettime(CLOCK_MONOTONIC, &m0);
    rc = pthread_cond_timedwait(&scv, &smx, &ts);
    clock_gettime(CLOCK_MONOTONIC, &m1);
    pthread_mutex_unlock(&smx);
    CHECK(rc == ETIMEDOUT && ms(&m0, &m1) >= 80, "static PTHREAD_COND/MUTEX_INITIALIZER timedwait rc=%d (ETIMEDOUT=260) after %.1f ms", rc, ms(&m0, &m1));
    /* pthread_attr: stacksize + joinable thread, then detached thread signalling through the cond */
    { pthread_attr_t a; pthread_t t; void *ret = 0;
      pthread_attr_init(&a); pthread_attr_setstacksize(&a, 512 * 1024);
      rc = pthread_create(&t, &a, thr, (void *)1);
      if (rc == 0) rc = pthread_join(t, &ret);
      CHECK(rc == 0 && ret == (void *)0x1234 && flag == 2, "pthread_attr stacksize 512K + join rc=%d ret=%p flag=%d", rc, ret, flag);
      pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED); pthread_attr_setstacksize(&a, 512 * 1024);
      pthread_mutex_lock(&smx); flag = 0;
      rc = pthread_create(&t, &a, thr, (void *)5);
      clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 2;
      while (rc == 0 && flag == 0) if (pthread_cond_timedwait(&scv, &smx, &ts)) break;
      pthread_mutex_unlock(&smx);
      CHECK(rc == 0 && flag == 6, "detached thread + cond_broadcast rc=%d flag=%d", rc, flag);
      CHECK(pthread_join(t, 0) != 0, "detached thread is not joinable (PTHREAD_CREATE_DETACHED=1)"); }
    /* sigaction SA_SIGINFO */
    { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_usr1; sa.sa_flags = SA_SIGINFO;
      rc = sigaction(SIGUSR1, &sa, 0); kill(getpid(), SIGUSR1); nanosleep(&sl, 0);
      CHECK(rc == 0 && sig_seen == SIGUSR1 && sig_no == SIGUSR1, "sigaction SA_SIGINFO: seen=%d si_signo=%d si_code=%d", sig_seen, sig_no, sig_code);
      signal(SIGUSR1, SIG_DFL); }
    /* mmap */
    p = mmap(0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p != MAP_FAILED) { memset(p, 0x5a, 65536); }
    CHECK(p != MAP_FAILED && ((unsigned char *)p)[65535] == 0x5a, "mmap PROT_READ|WRITE MAP_PRIVATE|MAP_ANON -> %p", p);
    if (p != MAP_FAILED) munmap(p, 65536);

    /* part 2: libcicaa.so */
    { void *h = dlopen(lib, RTLD_NOW); const char *(*s)(void); int (*b)(void); int (*t1)(int);
      const char *(*ver)(void);
      static const char *tests[] = { "mbedtls_sha256_self_test", "mbedtls_sha512_self_test", "mbedtls_sha1_self_test",
          "mbedtls_aes_self_test", "mbedtls_gcm_self_test", "mbedtls_base64_self_test", "mbedtls_mpi_self_test",
          "mbedtls_rsa_self_test", "mbedtls_ecp_self_test", "mbedtls_ctr_drbg_self_test", 0 };
      int i;
      CHECK(h != 0, "dlopen(%s): %s", lib, h ? "ok" : dlerror());
      if (h) {
        s = (const char *(*)(void))dlsym(h, "cicaa_status"); b = (int (*)(void))dlsym(h, "cicaa_busy");
        CHECK(s && b && !strcmp(s(), "not started") && b() == 0, "cicaa_status='%s' busy=%d", s ? s() : "?", b ? b() : -1);
        ver = (const char *(*)(void))dlsym(h, "mbedtls_version_get_string_full");
        CHECK(ver && strstr(ver(), "3.6.7"), "mbed TLS version '%s'", ver ? ver() : "?");
        for (i = 0; tests[i]; i++) {
          t1 = (int (*)(int))dlsym(h, tests[i]);
          if (!t1) { CHECK(0, "%s not exported", tests[i]); continue; }
          clock_gettime(CLOCK_MONOTONIC, &m0); rc = t1(1); clock_gettime(CLOCK_MONOTONIC, &m1);
          CHECK(rc == 0, "%s rc=%d (%.0f ms)", tests[i], rc, ms(&m0, &m1));
        }
        /* no dlclose: keep it simple, process exits */
      }
    }
    printf("RESULT %s (%d failures)\n", fails ? "FAIL" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
