/* AAPlugin: Android Auto for the BMW CIC HIGH (QNX 6.3.2, SH4, HmiMain 9283417A).
 *
 * One HMI page: [Connect] [Disconnect] [Zoom Mode] [Switch Audio] [Logging] + one status
 * line "Screen: ...".
 *
 *  Connect  -> dlopen libcicaa.so (AA protocol over USB, TLS, channels) and start it.
 *           -> patched DM642 DSP image is linked in RAM (dspload on) once per boot.
 *           -> when the first phone video arrives: native HMI video route
 *              (audio C4, video source 8 -> sink 1, StartVideo, geometry, layer 26,
 *              menu layer alpha 0) and the cicaalive process feeds the DSP.
 *           -> our TerminalUI page (210) takes the iDrive: rotary/push/directions go
 *              to the phone. MENU leaves AA (it keeps running); pressing
 *              Connect again brings it back. The AA "exit" icon also leaves.
 *  Disconnect -> ends the AA session on the phone too (ByeByeRequest).
 *  Switch Audio -> BT Audio (default: phone music over Bluetooth, CIC source kept) or
 *              AA Audio (all AA audio over USB -> DSP); takes effect at the next Connect.
 *  Zoom Mode -> Normal / Fullscreen / Stretched (see screen_mode()).
 *  Keys     -> in AA Audio mode the steering-wheel and panel skip keys go to the phone
 *              as media next/previous (see key_hook()).
 *  GPS      -> the CIC position (RHMI data model vehicle.location) goes to the phone
 *              while AA runs (see onLocation()).
 *  Voice    -> v3.1, E61 only, OPT-IN with mic.txt "on": car microphone for the AA
 *              assistant (speech connection 0x31 while the phone has the mic open) and
 *              the steering-wheel voice key (PTT) -> assistant while AA is shown
 *              (see the "car microphone" section).
 *  Logging  -> creates/removes /mnt/hbdebug/aap/logs.on. Nothing is written
 *              anywhere unless it is ON; then logs go to /mnt/hbdebug/aap/logs/.
 *
 * Private HmiMain ABI (fixed addresses) is checked against code signatures before
 * any call; on mismatch nothing is touched. Addresses are written for the E9x build
 * and translated for other known builds (iba_profiles.h). Native HMI services are only used on
 * the HMI ProcUnit thread (marshalled through the HMI executor). */
namespace bmw {
class IDispatcher;
class Bundle;
class Parcel;
class Variant { public: unsigned int type() const; };
template <class K, class V> class Map {
public:
    void* getAssocAt(const K&, unsigned int&) const;
};
template <class T> class BasicString {
public:
    explicit BasicString(const T*);
    BasicString(const BasicString&);
    ~BasicString();
    const T* c_str() const;
    unsigned int length() const;
private:
    T* data;
};
/* Verified layout: operator() == stub(object, parcel). object != 0. */
template <class R, class A1, class A2, class A3, class A4> class Delegate {
public:
    void* object;
    R (*stub)(void*, A1);
};
class PluginApp {
public:
    void updateModel(unsigned, int);
    PluginApp(IDispatcher&, BasicString<char>, const Bundle& dependencies, const Bundle& parameters);
    void addHandler(unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    void addHandler(unsigned, unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    /* addHandlerWithMap (E9x firmware) is looked up with dlsym: E61 4.6.11 has no such
       function, a direct import would stop the plugin from loading there. */
    void updateModel(unsigned, const char*);
    void triggerEvent(unsigned);
private:
    unsigned int reserved[128];   /* deliberately oversized (native layout >= 268 B) */
};
}

#include "aap_paths.h"

/* QNX 6.3 libc (no C++ runtime headers available for this target). */
extern "C" {
int open(const char*, int, ...);
int write(int, const void*, unsigned int);
int close(int);
int read(int, void*, unsigned int);
long lseek(int, long, int);
int unlink(const char*);
int mkdir(const char*, int);
int access(const char*, int);
struct timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int, struct timespec*);
int nanosleep(const struct timespec*, struct timespec*);
unsigned int sleep(unsigned int);
int pthread_create(int*, const void*, void* (*)(void*), void*);
int pthread_detach(int);
int pthread_join(int, void**);
int pthread_self(void);
int pthread_mutex_init(void*, const void*);
int pthread_mutex_lock(void*);
int pthread_mutex_unlock(void*);
void* dlopen(const char*, int);
void* dlsym(void*, const char*);
int spawnl(int, const char*, const char*, ...);
int waitpid(int, int*, int);
int shm_open(const char*, int, ...);
void* mmap(void*, unsigned int, int, int, int, long);
int* __get_errno_ptr(void);
}
#define errno (*__get_errno_ptr())
#define ECHILD 10
#define EINTR 4
#define P_NOWAIT 1
#define WNOHANG 0x0040
#define O_WRONLY 0x0001
#define O_APPEND 0x0008
#define O_CREAT  0x0100
#define O_TRUNC  0x0200

typedef char pointer_must_be_32_bits[sizeof(void*) == 4 ? 1 : -1];
typedef bmw::Delegate<bool, const bmw::Parcel&, void, void, void> Handler;
typedef char delegate_must_be_two_words[sizeof(Handler) == 8 ? 1 : -1];

/* IDs must match AAPlugin.xml. 185 and 204 keep their numbers from the first release
 * but have new jobs (185 was Logs, 204 the toolbar Back button of the AA page). */
enum {
    ACTION_BACK_MAIN = 3,          /* hmiAction -> page 10 */
    ACTION_CONNECT = 181, ACTION_ZOOM = 185, ACTION_LOGS = 204, ACTION_DISCONNECT = 187,
    ACTION_AUDIO = 189,
    MODEL_STATUS = 182,            /* connection status text (kept, no label on the page) */
    MODEL_SCREEN = 186,            /* "Screen: <mode>[ | Logs ON]" line */
    PAGE_MAIN = 10, PAGE_MAIN_FIRST = 11,
    AA_SCREEN = 210, AA_KEYS = 211,
    EVENT_OPEN_AA = 202, EVENT_MAIN = 206
};

/* ---------------- small helpers (no printf in the plugin) ---------------- */
static unsigned int put_int(char* buf, unsigned int pos, int v) {
    char tmp[12]; unsigned int n = 0;
    unsigned int u = v < 0 ? (unsigned int)(-v) : (unsigned int)v;
    if (v < 0) buf[pos++] = '-';
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) buf[pos++] = tmp[--n];
    return pos;
}
static unsigned int put_str(char* buf, unsigned int pos, const char* s) {
    while (*s) buf[pos++] = *s++;
    return pos;
}
static unsigned int str_eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static void copy_str(char* to, const char* from, unsigned cap) {
    unsigned i = 0; for (; from && from[i] && i + 1 < cap; ++i) to[i] = from[i]; to[i] = 0;
}
static long mono_ms() {
    struct timespec t; clock_gettime(2 /* CLOCK_MONOTONIC */, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}
static int file_exists(const char* p) { return access(p, 0) == 0; }

/* ---------------- logging: only while logs.on exists ---------------- */
/* v2: buffered. v1 opened/wrote/closed plugin.log on the HDD for every line, partly on
 * the HMI thread (every native step logs "BEFORE ...", GPS once a second). Now alog()
 * only copies the line into RAM under a mutex; a small thread writes the buffer every
 * AAP_LOG_FLUSH_MS. At most AAP_LOG_MAX_PER_S lines per second (the rest is counted). */
static volatile int g_logs = 0;
static unsigned long g_lg_mtx[16];
static int g_lg_mtx_ok = 0;
static char g_lg_buf[16384];
static unsigned g_lg_len = 0, g_lg_drop = 0, g_lg_cnt = 0;
static long g_lg_sec = -1;
static volatile int g_lg_run = 0;
static int g_lg_tid = 0;
static int alog(const char* s) {
    if (!g_logs || !g_lg_mtx_ok) return 1;
    unsigned n = 0; while (s[n] && n < 400) ++n;
    struct timespec t; clock_gettime(2 /* CLOCK_MONOTONIC */, &t);
    /* v3: "[sssss.mmm] " monotonic time (CIC uptime), to line up with the other logs */
    char ts[16]; unsigned k = 0; unsigned long sec = (unsigned long)t.tv_sec % 100000UL, ms = (unsigned long)t.tv_nsec / 1000000UL;
    ts[k++] = '[';
    for (unsigned long d = 10000UL; d; d /= 10) ts[k++] = (char)('0' + sec / d % 10);
    ts[k++] = '.'; ts[k++] = (char)('0' + ms / 100); ts[k++] = (char)('0' + ms / 10 % 10); ts[k++] = (char)('0' + ms % 10);
    ts[k++] = ']'; ts[k++] = ' ';
    pthread_mutex_lock(g_lg_mtx);
    if (t.tv_sec != g_lg_sec) { g_lg_sec = t.tv_sec; g_lg_cnt = 0; }
    if (++g_lg_cnt > AAP_LOG_MAX_PER_S || g_lg_len + k + n + 1 > sizeof g_lg_buf) ++g_lg_drop;
    else {
        for (unsigned i = 0; i < k; ++i) g_lg_buf[g_lg_len++] = ts[i];
        for (unsigned i = 0; i < n; ++i) g_lg_buf[g_lg_len++] = s[i];
        g_lg_buf[g_lg_len++] = '\n';
    }
    pthread_mutex_unlock(g_lg_mtx);
    return 1;
}
static void alog_flush() {
    static char out[sizeof g_lg_buf];
    if (!g_lg_mtx_ok) return;
    pthread_mutex_lock(g_lg_mtx);
    unsigned n = g_lg_len, drop = g_lg_drop;
    for (unsigned i = 0; i < n; ++i) out[i] = g_lg_buf[i];
    g_lg_len = 0; g_lg_drop = 0;
    pthread_mutex_unlock(g_lg_mtx);
    if (!n && !drop) return;
    int f = open(AAP_LOGDIR "/plugin.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (f < 0) return;
    if (n) write(f, out, n);
    if (drop) { char b[48]; unsigned k = 0; const char* t = "(log lines dropped: ";
        while (*t) b[k++] = *t++;
        char tmp[12]; unsigned m = 0; do { tmp[m++] = (char)('0' + drop % 10); drop /= 10; } while (drop);
        while (m) { b[k++] = tmp[--m]; }
        b[k++] = ')'; b[k++] = '\n'; write(f, b, k); }
    close(f);
}
static void* alog_thread(void*) {
    struct timespec tick = {0, 200000000};
    unsigned n = 0;
    while (g_lg_run) {
        nanosleep(&tick, 0);
        if (++n >= AAP_LOG_FLUSH_MS / 200) { n = 0; alog_flush(); }
    }
    alog_flush();
    return 0;
}
static void alog_start() {          /* HMI thread (create / Logging button) */
    if (!g_lg_mtx_ok) g_lg_mtx_ok = pthread_mutex_init(g_lg_mtx, 0) == 0;
    if (!g_lg_mtx_ok || g_lg_run) return;
    g_lg_run = 1;
    if (pthread_create(&g_lg_tid, 0, &alog_thread, 0) != 0) { g_lg_run = 0; g_lg_tid = 0; }
}
static void alog_stop() {           /* aap_destroy: join so the thread never outlives the plugin */
    if (!g_lg_run) { alog_flush(); return; }
    g_lg_run = 0;
    if (g_lg_tid) pthread_join(g_lg_tid, 0);
    g_lg_tid = 0;
}
static void alog_val(const char* tag, int value) {
    if (!g_logs) return;
    char b[112]; unsigned n = put_str(b, 0, tag); n = put_str(b, n, "="); n = put_int(b, n, value); b[n] = 0; alog(b);
}

/* ---------------- UI: serialise worker-thread updates ---------------- */
static bmw::PluginApp* g_app = 0;
static unsigned long g_ui_mtx[16];
static volatile int g_ui_ready = 0;
static int g_hmi_tid = -1;
struct UiGuard {
    int locked;
    UiGuard() : locked(0) { if (g_ui_ready && pthread_self() != g_hmi_tid) { pthread_mutex_lock(g_ui_mtx); locked = 1; } }
    ~UiGuard() { if (locked) pthread_mutex_unlock(g_ui_mtx); }
};
static inline void ui(bmw::PluginApp* a, unsigned m, const char* v) { UiGuard g; a->updateModel(m, v ? v : ""); }
static int spawn(void* (*fn)(void*)) {
    int tid = 0; int rc = pthread_create(&tid, 0, fn, 0);
    if (rc == 0) pthread_detach(tid);
    return rc;
}
static const char* snap(const char* src, char* buf, unsigned int cap) {
    unsigned int i = 0;
    if (src) for (; i + 1 < cap && src[i]; ++i) buf[i] = src[i];
    buf[i] = 0; return buf;
}
static void status_line(bmw::PluginApp* app);
static void add(bmw::PluginApp* app, unsigned id, bool (*stub)(void*, const bmw::Parcel&)) {
    Handler h; h.object = app; h.stub = stub; app->addHandler(id, h);
}

/* ---------------- libcicaa (AA protocol) ---------------- */
typedef int (*fn_int)(void);
typedef const char* (*fn_str)(void);
typedef int (*fn_input)(int, int, int);
typedef void (*fn_void)(void);
static fn_int g_aa_start = 0, g_aa_busy = 0, g_aa_proj = 0;
static fn_str g_aa_status = 0, g_aa_result = 0;
static fn_str g_aa_event = 0;   /* v4.5.2: optional libcicaa export, IDR / phone stream restart markers */
static fn_input g_aa_input = 0;
static fn_void g_aa_project = 0;
typedef void (*fn_setlayout)(int, int);
static fn_setlayout g_aa_setlayout = 0;   /* v2 libcicaa exports, optional (dlsym) */
static fn_int g_aa_layout = 0;
typedef void (*fn_setint)(int);
static fn_int g_aa_mic_route = 0;          /* v3.1 libcicaa exports, optional (dlsym) */
static fn_setint g_aa_mic_routed = 0, g_aa_mic_allow = 0;
static fn_int g_aa_voice = 0;               /* v4.6.2-mic: AA voice session active (libcicaa) */
static fn_int g_aa_speech_want = 0;         /* mic-up1218: libcicaa speech level 0/1 mic/2 voice (optional) */
static fn_setint g_aa_voice_conn = 0;       /* mic-up1218: libcicaa may write FABNavi (0x58 granted), optional */
static fn_int g_aa_voice_busy = 0;          /* mic-up1218 review B1: helper still has FABNavi open, optional */
static void mic_allow_update();
static int g_mic_on = 0;                   /* v3.1: mic.txt "on" (read at the first Connect) */
static volatile int g_aa_polling = 0;
static volatile int g_live_disp = 0;      /* AA video on screen */
static volatile int g_live_user = 0;      /* user wants AA on screen */
static volatile int g_focus_left = 0;     /* AA display was left by a focus loss (MENU, PDC...) */
static long g_live_disp_ms = 0;
/* v2: E61 4.6.11 (profile flag IBA_F_AUX_TUI): no AA page; the plugin page stays the HMI
 * page under the picture, so the HMI menu layer is hidden in every screen mode and the
 * iDrive is taken from the controller proxies (v3: CCS hooks) / the page's own buttons. */
static int g_e61 = 0;
static volatile int g_btn_cur = -1, g_btn_last = -1;   /* focused page button (index), last one */
static volatile long g_btn_lost_ms = 0;               /* a page button lost the focus (0 = none) */
static int g_idrive_off = 0, g_idrive_inv = 0;        /* idrive.txt: off / invert */
static int g_idrive_share = 0;                         /* v4.2 idrive.txt "share": CIC also gets the keys (v4.1) */
static unsigned long g_idrive_pass = 1ul << 1;         /* v4.2 keys still given to the CIC while AA is shown (MENU) */
static void zbe_release();
static int g_zbe_rot_ok = 0, g_zbe_push_ok = 0, g_rev_ok = 0;   /* v3 hooks installed (E61) */
static volatile int g_reverse = 0;
static volatile long g_reverse_ms = 0;         /* last reverse change */
static volatile long g_zbe_press_ms = 0;       /* last ZBE key press (any key), its HMI code */
static volatile int g_zbe_press_key = -1;
static volatile long g_zbe_rot_ms = 0;         /* last rotary step */
static volatile int g_zbe_held = 0;            /* Android keycode held down on the phone */
static volatile long g_zbe_held_ms = 0;
/* v3 auto return (E61): how the AA display was left and whether it comes back by itself.
 *   RET_NONE  user left on purpose (MENU, OPTION, RADIO...): Connect brings AA back (as v2)
 *   RET_PAGE  next time the plugin page gets the focus, AA resumes without Connect
 *   RET_TIMED like RET_PAGE, and the plugin itself opens its page again (event 206) once
 *             the cause is over (reverse gear off 5 s / 4 s after a popup) */
enum { RET_NONE, RET_PAGE, RET_TIMED };
static volatile int g_ret = RET_NONE;
static volatile long g_ret_loss_ms = 0, g_ret_next_ms = 0;
static volatile int g_ret_tries = 0;
static long g_view_ret_ms[3];                         /* review J1: last auto returns armed by view_left(), at most 3 in 60 s */
static volatile int g_page_focus = -1;                /* E61: last focus report of the plugin page, -1 = none since Connect */
static volatile int g_page_wait = 0;                  /* page came back in reverse: resume 5 s after it (ret_check) */
static volatile int g_start_direct = 0;               /* onConnect asked for the display itself: the poll thread must know, to stop it again */
static volatile long g_bounce_ms = 0;                 /* page left right after a key AA got */
static long g_bounce_hist[3] = {0, 0, 0};
/* AA shown and the plugin page (hidden) still has the HMI focus: iDrive belongs to AA */
static int aa_input_mode() {
    return g_e61 && g_live_disp && g_live_user && !g_focus_left && (unsigned long)(mono_ms() - g_live_disp_ms) > 1000UL;
}
static void leave_aa(const char* why) {
    if (!g_live_disp || !g_live_user) return;
    if ((unsigned long)(mono_ms() - g_live_disp_ms) <= 2000UL) return;   /* start-up events */
    g_live_user = 0; g_focus_left = 1; g_btn_lost_ms = 0; g_bounce_ms = 0;
    zbe_release();
    alog(why);
}
/* upstream-1218, PLAN 07.12 (PDC screen thrown to "Connect"): the HMI's active application, read-only.
 * Idea from the camera guard of josemalm32 beterFlowControl 29d5fdb / the CarPlay port (row
 * "B1003-500-0947B"), re-verified on the car's HmiMain (tools/openplugin/check_zbe.py): the static
 * CHmiApplicationManager is at 0x08dc6f08 (getInstance 0x087673ec returns GOT+0x6bf1c), its vptr is
 * _ZTV22CHmiApplicationManager + 8, word 15 (+60) is the active application (vtable slot 5 0x08767710
 * stores it, slot 6 0x087678c8 returns it). Upstream's "ids 11..13 = PDC/camera" is NOT assumed (not
 * provable for this build): only "the same application as while AA was on screen" is used.
 * -1 = unknown (other build, checks failed, object not constructed). */
static const unsigned long kAppMgr = 0x08dc6f08UL, kAppMgrVptr = 0x08d005bcUL, kAppGetter = 0x087678c8UL;
static int g_appmgr_ok = -1;
static int active_app() {
    if (!g_e61) return -1;
    if (g_appmgr_ok < 0) {
        void* self = dlopen(0, 2);
        const unsigned long* vt = self ? (const unsigned long*)dlsym(self, "_ZTV22CHmiApplicationManager") : 0;
        const unsigned long* g = (const unsigned long*)kAppGetter;
        g_appmgr_ok = vt && (unsigned long)vt + 8 == kAppMgrVptr && vt[2 + 6] == kAppGetter &&
                      g[0] == 0x4f222fe6UL && g[1] == 0x504f6ef3UL;   /* getter: ... mov.l @(60,r4),r0 */
        alog_val("active application reader (appmgr checks)", g_appmgr_ok);
    }
    if (!g_appmgr_ok) return -1;
    const volatile unsigned long* m = (const volatile unsigned long*)kAppMgr;
    if (m[0] != kAppMgrVptr) return -1;
    return (int)m[15];
}
/* application AA runs in (two equal samples while AA is on screen), and the one at the auto-return arming */
static volatile int g_page_app = -1;                   /* application of our page, read when Connect is pressed on it */
static volatile int g_aa_app = -1, g_ret_app = -1;
static int g_aa_app_seen = -1, g_ret_same = 0, g_ret_app_log = -2;

/* ---------------- iDrive -> Android keycodes ---------------- */
/* TerminalUI (car-verified): field11 low16 = key, high16 = detents; field12 != 0 = down.
 * CIC keys: 8 push, 9 north, 10 south, 11 west, 12 east, 13/14 rotary, 2 back. */
static unsigned short g_keymap[64];
static void keymap_load() {
    for (int i = 0; i < 64; ++i) g_keymap[i] = 0;
    g_keymap[2] = 4;  g_keymap[8] = 23;                       /* BACK, DPAD_CENTER */
    g_keymap[9] = 19; g_keymap[10] = 20; g_keymap[11] = 21; g_keymap[12] = 22;   /* DPAD up/down/left/right */
    int f = open(AAP_KEYMAP, 0);
    if (f < 0) return;
    char b[512]; int n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return;
    b[n] = 0;
    int vals[2], k = 0, v = 0, in = 0;
    for (int i = 0; i <= n; ++i) {
        char c = b[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); in = 1; continue; }
        if (in) { vals[k++] = v; v = 0; in = 0; }
        if (k == 2) { if (vals[0] < 64) g_keymap[vals[0]] = (unsigned short)vals[1]; k = 0; }
        if (c == '\n') k = 0;
    }
}
static void aa_forward_key(const unsigned* v, unsigned valid) {
    if (!g_live_disp || !g_aa_input || !(valid & (1u << 11))) return;
    unsigned key = v[11] & 0xffff, steps = v[11] >> 16; if (!steps) steps = 1;
    unsigned f12 = (valid & (1u << 12)) ? v[12] : 1;
    int down = f12 != 0;
    if (g_logs) {
        char b[80]; unsigned n = put_str(b, 0, "KEY "); n = put_int(b, n, (int)key);
        n = put_str(b, n, " steps="); n = put_int(b, n, (int)steps); n = put_str(b, n, " down="); n = put_int(b, n, down); b[n] = 0; alog(b);
    }
    if (key == 13) g_aa_input(CICAA_IN_REL, 65536, (int)steps);          /* rotary clockwise */
    else if (key == 14) g_aa_input(CICAA_IN_REL, 65536, -(int)steps);    /* rotary counter-clockwise */
    else if (key < 64 && g_keymap[key]) g_aa_input(CICAA_IN_KEY, g_keymap[key], down);
}
typedef bmw::Map<unsigned, bmw::Variant> KeyMap;
typedef bmw::Delegate<bool, const KeyMap&, void, void, void> KeyHandler;
static void key_sample(int focus, const KeyMap* map) {
    unsigned values[16], valid = 0;
    for (unsigned i = 0; i < 16; ++i) values[i] = 0;
    /* const getAssocAt returns an existing node; Variant is node+12. Types 16/19 verified. */
    if (map && reinterpret_cast<const unsigned*>(map)[1] != 0) {
        for (unsigned i = 0; i < 16; ++i) {
            unsigned hash = 0;
            const unsigned char* node = static_cast<const unsigned char*>(map->getAssocAt(i, hash));
            if (!node) continue;
            const bmw::Variant* value = reinterpret_cast<const bmw::Variant*>(node + 12);
            const unsigned* container = *reinterpret_cast<const unsigned* const*>(value);
            if (!container) continue;
            unsigned type = value->type();
            if (type == 16 || type == 19) {
                values[i] = type == 19 ? reinterpret_cast<const unsigned char*>(container)[4] : container[1];
                if ((i == 11 && type == 16) || ((i == 12 || i == 13) && type == 19)) valid |= 1u << i;
            }
        }
    }
    if (!focus) {
        /* First key on the (empty) AA page after a focus loss: bring the picture back
           instead of sending the key to the phone (fallback for the focus path below). */
        if (g_focus_left && !g_live_user && g_aa_polling) { g_live_user = 1; g_focus_left = 0; alog("key -> resume AA display"); return; }
        aa_forward_key(values, valid);
        return;
    }
    /* MENU / leaving our page while AA is shown -> back to the car UI (AA keeps running). */
    if (g_live_disp) {
        if ((unsigned long)(mono_ms() - g_live_disp_ms) > 2000UL) { g_live_user = 0; g_focus_left = 1; alog("focus lost -> leave AA display"); }
        return;
    }
    /* Focus came back to the AA page (end of PDC/reverse camera, BACK from the menu, an
       OPTION overlay closed...): resume the display by itself, the session never stopped. */
    if (g_focus_left && g_aa_polling) { g_focus_left = 0; g_live_user = 1; alog("focus back -> resume AA display"); }
}
static bool onKeys(void*, const KeyMap& map) { key_sample(0, &map); return false; }
static bool onFocus(void*, const KeyMap& map) { key_sample(1, &map); return false; }

/* ======================= native HMI video route ======================= */
#include "iba_state.h"
#include "iba_firmware.h"
#include "iba_marshal.h"
#include "iba_profiles.h"
#include "hud_send.h"
/* HmiMain build profile (iba_profiles.h). 0 until iba_profile_select() found one;
 * until then iba_a() returns the E9x address unchanged. */
static const IbaProfile* g_iba_profile = 0;
static int g_iba_profile_done = 0;
static unsigned long iba_xlat(const IbaProfile* p, unsigned long a) {
    for (unsigned i = 0; p && i < p->nxlat; ++i) if (p->xlat[i].from == a) return p->xlat[i].to;
    return a;
}
static unsigned long iba_a(unsigned long a) { return iba_xlat(g_iba_profile, a); }
static int iba_sig_ok(const IbaProfile* p, unsigned long a, const unsigned char* bytes) {
    for (unsigned i = 0; i < p->nskip; ++i) if (p->skip[i] == a) return 1;
    for (unsigned i = 0; i < p->nfix; ++i) if (p->fix[i].from == a) { bytes = p->fix[i].bytes; break; }
    const unsigned char* code = (const unsigned char*)iba_xlat(p, a);
    for (unsigned j = 0; j < 32; ++j) if (code[j] != bytes[j]) return 0;
    return 1;
}
/* First profile whose anchors and marshal fingerprints all match the running HmiMain. */
static const IbaProfile* iba_profile_select() {
    if (g_iba_profile_done) return g_iba_profile;
    g_iba_profile_done = 1;
    for (unsigned p = 0; p < IBA_N(kIbaProfiles); ++p) {
        const IbaProfile* pr = &kIbaProfiles[p];
        int bad = 0;
        for (unsigned i = 0; !bad && i < IBA_N(kIbaAnchors); ++i) bad = !iba_sig_ok(pr, kIbaAnchors[i].address, kIbaAnchors[i].bytes);
        for (unsigned i = 0; !bad && i < IBA_N(kIbaMarshalSigs); ++i) bad = !iba_sig_ok(pr, kIbaMarshalSigs[i].address, kIbaMarshalSigs[i].bytes);
        if (!bad) { g_iba_profile = pr; return pr; }
    }
    return 0;
}
static int auto_busy_control();
static int tui_allowed();
static int g_tui_opened = 0;   /* our terminalUI page (210) was opened for the running display */
static void auto_tick(bmw::PluginApp*);
static int auto_is_shutdown();
static void auto_fail_control(const char*);
static const char* volatile g_iba_msg = "";
static void iba_ui(bmw::PluginApp*, const char* s) { g_iba_msg = s; alog(s); }
static IbaState g_iba;
static unsigned long g_iba_target[5];   /* CDelegateTarget: vptr + 16-byte list */
static int g_iba_target_live = 0, g_iba_checked = 0;
static int g_iba_tid = -1;
static int g_iba_sig_bad = 0;
static void *g_iba_cm = 0, *g_iba_aux = 0, *g_iba_vcm = 0, *g_iba_sink = 0;
static void* g_iba_mgr = 0;
static unsigned g_iba_sequence = 0;
static unsigned char g_iba_alpha = 0;
static int g_iba_layer = 0, g_iba_source_changed = 0, g_iba_previous_source = 0;
static int g_iba_suspended = 0;
static short g_iba_rect[2][4];
static int g_iba_restore_sent = 0, g_iba_restore_failed = 0;
static const char* const kIbaNames[] = {"check", "request audio C4", "select file",
 "connect video 8->1", "start video", "show layer", "stop video",
 "disconnect video", "release audio", "waiting for ACK", "video running", "finished", "failed"};
/* HmiMain LayerToolkit helper (enable layer 26), as the factory USB player uses it. */
static const unsigned long kLayerHelper = 0x08add9d4UL;
/* Proxy field (offsets written for the E9x build; profile off_delta for older builds). */
static void* iba_off(void* p, unsigned n) { return (char*)p + (int)n + (g_iba_profile ? g_iba_profile->off_delta : 0); }
/* ProcUnit -> CHmiExecutorTask */
static void* iba_exec(void* pu) { return (char*)pu + (g_iba_profile && g_iba_profile->exec_off ? g_iba_profile->exec_off : 0x3c8); }
/* COSQNXGFLayerMgr setAlpha slot (getAlpha is the next one) */
static unsigned lmgr_set_slot() { return g_iba_profile && g_iba_profile->lmgr_alpha_slot ? g_iba_profile->lmgr_alpha_slot : 14; }
static int iba_before(const char* tag) {
    if (g_logs) { char b[112]; unsigned n = put_str(b, 0, "BEFORE "); n = put_str(b, n, tag); b[n] = 0; alog(b); }
    if (pthread_self() != g_iba_tid) { g_iba.failed = 1; return 0; }
    return 1;
}
static int iba_event(IbaOp op, unsigned h, int ok) {
    if (pthread_self() != g_iba_tid) { g_iba_suspended = 1; return 0; }
    int accepted = g_iba.ack(op, h, ok);
    if (accepted) { alog_val(kIbaNames[op], ok); }
    return accepted;
}
/* v3.1: answers to the plugin's own speech-route requests (0x31, C4 again) are taken first */
static int mic_route_ack(int build, unsigned h, int ok, int err);
static int mic_route_busy();
static int mic_up_stop_wait();
static int view_in_front(); static int view_guard(); static void view_left(); static void page_app_learn();   /* PDC / camera guard */
static int g_mic_up = 0;                   /* route=up */
static void mic_tick(int playing, int stopping);
static void mic_route_reset();
/* v4.6.2-mic: the error callbacks get (handle, error code, CSvcStream) = CHmiAudioSink::onErrorAck-
 * BuildHighSyncConnection(t, h, CSvcStream); the code is logged for the plugin's own 0x31 requests */
static void iba_audio_ack(void*, unsigned short h) { if (mic_route_ack(1, h, 1, -1)) return; iba_event(IBA_AUDIO, h, 1); }
static void iba_audio_err(void*, unsigned short h, unsigned char e) { if (mic_route_ack(1, h, 0, e)) return; iba_event(IBA_AUDIO, h, 0); }
static void iba_release_ack(void*, unsigned short h) { if (mic_route_ack(0, h, 1, -1)) return; iba_event(IBA_RELEASE, h, 1); }
static void iba_release_err(void*, unsigned short h, unsigned char e) { if (mic_route_ack(0, h, 0, e)) return; iba_event(IBA_RELEASE, h, 0); }
static void iba_file_ack(void*) {}
static void iba_file_err(void*, unsigned char) {}
static void iba_conn_ack(void*, unsigned short h, int src, int sink) { if (src == 8 && sink == 1) iba_event(IBA_CONNECT, h, 1); }
static void iba_conn_err(void*, unsigned short h, unsigned char) { iba_event(IBA_CONNECT, h, 0); }
static void iba_disconn_ack(void*, unsigned short h, int src, int sink) { if (src == 8 && sink == 1) iba_event(IBA_DISCONNECT, h, 1); }
static void iba_disconn_err(void*, unsigned short h, unsigned char) { iba_event(IBA_DISCONNECT, h, 0); }
static void iba_start_ack(void*, unsigned short h) { iba_event(IBA_START, h, 1); }
static void iba_start_err(void*, unsigned short h, unsigned char) { iba_event(IBA_START, h, 0); }
static void iba_stop_ack(void*, unsigned short h) { iba_event(IBA_STOP, h, 1); }
static void iba_stop_err(void*, unsigned short h, unsigned char) { iba_event(IBA_STOP, h, 0); }
static void iba_deck(void*, void*) {}
static int iba_signatures() {
    const IbaProfile* pr = iba_profile_select();
    if (!pr) {   /* report the first anchor that differs from the E9x build */
        for (unsigned i = 0; i < IBA_N(kIbaAnchors); ++i)
            if (!iba_sig_ok(&kIbaProfiles[0], kIbaAnchors[i].address, kIbaAnchors[i].bytes)) {
                g_iba_sig_bad = (int)kIbaAnchors[i].address; alog_val("SIGNATURE_MISMATCH", g_iba_sig_bad); break;
            }
        return 0;
    }
    if (g_logs) {
        char b[160]; unsigned n = put_str(b, 0, "HmiMain profile "); n = put_str(b, n, pr->name);
        n = put_str(b, n, " off_delta="); n = put_int(b, n, pr->off_delta);
        n = put_str(b, n, " exec="); n = put_int(b, n, (int)(pr->exec_off ? pr->exec_off : 0x3c8));
        n = put_str(b, n, " lmgr_slot="); n = put_int(b, n, (int)lmgr_set_slot()); b[n] = 0; alog(b);
    }
    return 1;
}
static int iba_list(void* proxy, unsigned offset, void* cb, int property = 0) {
    typedef int (*AddListener)(void*, void*, void*, unsigned);
    if (!iba_before("register listener")) return 0;
    return ((AddListener)(property ? iba_a(0x082c2268UL) : iba_a(0x082c2148UL)))(iba_off(proxy, offset), g_iba_target, cb, 0);
}
/* hud-draw rc2: READ-ONLY probe of the CIC's own guidance state and of the HUD selection (writer
 * gate / HUD presence for later). Only with hud.txt whose first word is on / test, only on the E61
 * 4.6.11 HmiMain profile, only after exact code + vtable checks; otherwise nothing happens at all
 * (no hud.txt = default behaviour unchanged). Proven in probe/HmiMain (docs/HUD-MOST-RE.md §4):
 *  - CPxyNavigation getInstance 0x0898a85c (FBlock 82 dec), CRG_GuidanceActive = function object at
 *    proxy+0x14b8 (ctor 0x08988748 -> 0x089880cc, vptr 0x08d2d5fc); CNaviMainController reads it with
 *    getter 0x0898ce34: valid = *(f+100) != 0 (0x08a6cf90), value = u32 *(f+124);
 *  - CPxyHUD_Terminal getInstance 0x08a473f0 (FBlock 0x82), CHUDSelection at proxy+0x6c0 (ctor
 *    0x08a47340 -> 0x08a472d4, vptr 0x08d3a138); CStHUDController reads it with getter 0x08a47548:
 *    same valid flag, value = u16 *(f+124); both instance 0 as the HMI controllers use.
 * The plugin subscribes the properties exactly like its 7 video properties (iba_list(..., 1), callback
 * ignores its arguments) and only READS the words; nothing else of the CIC is called. */
struct HudProbe { const char* name; unsigned long get; const unsigned char* sig; unsigned off; unsigned long vptr; int u16;
                  void* fn; int last, n; };
static const unsigned char kHudGetNav[32] = {0xc6,0x2f,0xe6,0x2f,0x22,0x4f,0x0d,0xc7,0x0c,0xdc,0x0c,0x3c,0xf3,0x6e,0x43,0x65,
    0x0b,0xd1,0x03,0x01,0x52,0xe4,0x08,0x20,0x09,0x8d,0x00,0xe1,0x03,0x64,0x09,0xd0};
static const unsigned char kHudGetTerm[32] = {0xc6,0x2f,0xe6,0x2f,0x22,0x4f,0x0d,0xc7,0x0c,0xdc,0x0c,0x3c,0x43,0x65,0x14,0x94,
    0x0b,0xd1,0x03,0x01,0xf3,0x6e,0x08,0x20,0x09,0x8d,0x00,0xe1,0x03,0x64,0x09,0xd0};
/* getters 0x0898ce34 / 0x08a47548 have identical first 32 bytes (same template) */
static const unsigned char kHudGetter[32] = {0x86,0x2f,0x96,0x2f,0xc6,0x2f,0xe6,0x2f,0x22,0x4f,0x0e,0xc7,0x0d,0xdc,0x0c,0x3c,
    0xf3,0x6e,0x43,0x68,0x0c,0xd1,0x03,0x01,0x53,0x69,0x08,0x20,0x07,0x8f,0x83,0x61};
static const unsigned char kHudValid[16] = {0xe6,0x2f,0x22,0x4f,0xf3,0x6e,0x40,0x74,0x49,0x50,0xe3,0x6f,0x26,0x4f,0x0b,0x00};
static HudProbe g_hud_pr[2] = {
    {"CIC RG_GuidanceActive", 0x0898a85cUL, kHudGetNav, 0x14b8, 0x08d2d5fcUL, 0, 0, -2, 0},
    {"HUD_Terminal HUDSelection", 0x08a473f0UL, kHudGetTerm, 0x6c0, 0x08d3a138UL, 1, 0, -2, 0}};
static int hud_same_code(unsigned long a, const unsigned char* b, unsigned n) {
    const unsigned char* p = (const unsigned char*)a;
    for (unsigned i = 0; i < n; ++i) if (p[i] != b[i]) return 0;
    return 1;
}
static void hud_pr_read(HudProbe* h, const char* why) {
    if (!h->fn) return;
    const unsigned char* f = (const unsigned char*)h->fn;
    int valid = *(const unsigned long*)(f + 100) != 0;
    int v = !valid ? -1 : h->u16 ? (int)*(const unsigned short*)(f + 124) : (int)*(const unsigned long*)(f + 124);
    if (h->n++ && v == h->last) return;
    h->last = v;
    if (g_logs) {
        char b[112]; unsigned n = put_str(b, 0, "HUD "); n = put_str(b, n, h->name); n = put_str(b, n, "=");
        n = put_int(b, n, v);
        if (h == &g_hud_pr[0]) n = put_str(b, n, v < 0 ? " (not valid yet)" : v ? " (CIC guiding: HUD busy)" : " (CIC idle)");
        n = put_str(b, n, " via "); n = put_str(b, n, why); b[n] = 0; alog(b);
    }
}
static void hud_pr_cb0(void*, void*) { hud_pr_read(&g_hud_pr[0], "notification"); }
static void hud_pr_cb1(void*, void*) { hud_pr_read(&g_hud_pr[1], "notification"); }
static int hud_txt_on() {
    char b[8] = {0};
    int f = open(AAP_DIR "/hud.txt", 0);   /* O_RDONLY, as mic.txt */
    if (f < 0) return 0;
    int n = read(f, b, sizeof b - 1); close(f);
    if (n < 2) return 0;
    return (b[0] == 'o' && b[1] == 'n') || (n >= 4 && b[0] == 't' && b[1] == 'e' && b[2] == 's' && b[3] == 't');
}
static int g_hud_send = 0;               /* hud-send, hud.txt at every Connect: 1 "on send", 2 "look" (read and log only), 3 "test send" */
static void hud_probe_start() {   /* HMI thread, from iba_check after all its checks passed */
    if (!hud_txt_on()) return;
    if (!g_e61) { alog("HUD probe: not the E61 profile, off"); return; }
    if (!hud_same_code(0x0898ce34UL, kHudGetter, 32) || !hud_same_code(0x08a47548UL, kHudGetter, 32) ||
        !hud_same_code(0x08a6cf90UL, kHudValid, 16)) { alog("HUD probe: getter code differs, off"); return; }
    typedef void* (*Factory)(unsigned);
    for (int i = 0; i < (g_hud_send ? 1 : 2); ++i) {   /* hud-send: no HUDSelection subscription (it can request on MOST) */
        HudProbe* h = &g_hud_pr[i];
        if (!hud_same_code(h->get, h->sig, 32)) { alog("HUD probe: getInstance code differs, item off"); continue; }
        void* px = ((Factory)h->get)(0);
        if (!px) { alog("HUD probe: no proxy instance 0, item off"); continue; }
        if (*(const unsigned long*)((char*)px + h->off) != h->vptr) { alog("HUD probe: function vtable differs, item off"); continue; }
        h->fn = (char*)px + h->off;
        hud_pr_read(h, "start");
        /* iba_list adds the profile off_delta (-8) to its E9x-style offset: pass off + 8 */
        if (!iba_list(px, h->off + 8, i ? (void*)&hud_pr_cb1 : (void*)&hud_pr_cb0, 1)) alog("HUD probe: subscription failed (value read once)");
        else alog("HUD probe: subscribed (read-only)");
    }
}
/* ======================= hud-send: AA guidance on the factory HUD ======================= */
/* OPT-IN: hud.txt "test send" (one static arrow + "123 m" per Connect, only while standing, taken away after 6 s) or
 * "on send" (the phone's guidance); without the word "send" nothing below runs. "test look": areas and channel state are
 * read and logged, nothing hooked or drawn (the proxy is created: see hud_function). Only on the E61 4.6.11 HmiMain,
 * after all kHudFp code fingerprints and both vtable entries match.
 * Send path = HmiMain's own (create / add / send of CPxyHUD_Terminal, HMI thread); its gateway entry is wrapped only to
 * keep the area number (subtype 1, see hud_wire) for our six drawing functions, everything else passes unchanged; the
 * "unknown function" entry is wrapped so that the answers to them are counted instead of logged as errors.
 * BMW's guidance has priority: nothing is sent unless RG_GuidanceActive is valid and 0. Any mismatch, failed send or
 * refusals (3) = off until the next Connect. */
static HudAreas g_hud_ar;
static volatile int g_hud_ar_ok = 0;                       /* areas read for this Connect (poll thread -> HMI thread) */
static int g_hud_hooked = 0, g_hud_off = 0, g_hud_why = -1, g_hud_tested = 0;
static int g_hud_bg = 0;                                   /* hud.txt "on send bg": guidance also while the AA picture is off */
static volatile int g_hud_left = 0; static int g_hud_fail = 0;                 /* something of ours may be on the HUD (survives a Connect) / failed commands */
static int g_hud_ack = 0, g_hud_ack_clear = 0;             /* commands the HUD must still accept (HudQ.ack), 0 = none / they are a clear */
static unsigned g_hud_ack_good = 0, g_hud_ack_refused = 0; static long g_hud_ack_ms = 0, g_hud_ready_ms = 0;
static HudQ g_hud_q;
static HudState g_hud_st;
static volatile unsigned g_hud_good = 0, g_hud_refused = 0, g_hud_wired = 0, g_hud_unwired = 0;
typedef int (*fn_hud)(int*, char*, char*);
static fn_hud g_aa_hud = 0;                                /* cicaa_hud: 1 = v[4], dist[12], unit[4] filled and fresh */

static int hud_send_cfg() {
    char b[64]; int f = open(AAP_DIR "/hud.txt", 0), n;
    g_hud_bg = 0;
    if (f < 0 || !hud_txt_on()) { if (f >= 0) close(f); return 0; }
    n = read(f, b, sizeof b - 1); close(f);
    b[n > 0 ? n : 0] = 0;
    for (int i = 0; b[i]; ++i) if (b[0] == 'o' && b[i] == ' ' && b[i + 1] == 'b' && b[i + 2] == 'g' && b[i + 3] <= ' ') g_hud_bg = 1;
    for (int i = 0; b[i]; ++i) {
        const char* k = " send"; const char* l = " look"; int j = 0, m = 0;
        while (k[j] && b[i + j] == k[j]) ++j;
        while (l[m] && b[i + m] == l[m]) ++m;
        if (!k[j]) return b[0] == 't' ? 3 : 1;
        if (!l[m]) return 2;
    }
    return 0;
}
extern "C" __attribute__((visibility("hidden"))) int aap_hud_answer(void* self, unsigned fkt, const unsigned char* msg, unsigned long ret) {
    if (hud_ours(0x82, fkt & 0xffff, 6)) {
        /* r8 is the message only for the one caller whose code was read (HF_INCOMING) */
        unsigned op = ret == HUD_RET_UNKNOWN && msg ? msg[8] : 0;
        if (op == 0x0d || op == 0x0c) g_hud_good = g_hud_good + 1; else g_hud_refused = g_hud_refused + 1;
        return 1;
    }
    return ((int (*)(void*, unsigned))kHudFp[HF_UNKNOWN].at)(self, fkt);
}
#if defined(__SH4__) || defined(__sh__)
extern "C" __attribute__((visibility("hidden"))) int aap_hud_unknown(void*, unsigned);
__asm__(".text\n\t.align 2\n\t.globl aap_hud_unknown\n\t.hidden aap_hud_unknown\n\t.type aap_hud_unknown,@function\n"
        "aap_hud_unknown:\n\tmov r8,r6\n\tsts pr,r7\n\tmov.l 2f,r0\n\tbraf r0\n\tnop\n"
        "1:\t.align 2\n2:\t.long aap_hud_answer-1b\n");
#else
extern "C" int aap_hud_unknown(void* self, unsigned fkt) { return aap_hud_answer(self, fkt, 0, 0); }
#endif
typedef int (*HudGate)(void*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, const unsigned char*);
static int hud_gate(void* self, unsigned own, unsigned device, unsigned block, unsigned inst, unsigned fkt, unsigned op,
                    unsigned len, const unsigned char* data) {
    if (!hud_ours(block & 255, fkt & 0xffff, op & 255))
        return ((HudGate)kHudFp[HF_GATE].at)(self, own, device, block, inst, fkt, op, len, data);
    unsigned char m[HUD_HEAD + HUD_DATA_MAX];
    void* ch = (char*)self + HUD_HB_CHANNEL;
    unsigned n = hud_wire(m, device & 0xffff, inst & 255, fkt & 0xffff, data, len);
    int ok = n && ((int (*)(void*))kHudFp[HF_CH_OPEN].at)(ch) &&
             ((int (*)(void*, const void*, unsigned))kHudFp[HF_CH_WRITE].at)(ch, m, n);
    if (ok) g_hud_wired = g_hud_wired + 1; else g_hud_unwired = g_hud_unwired + 1;
    return ok;
}
static void hud_say(int why) {
    static const char* const t[] = {"HUD send: drawing", "HUD send: nothing to show", "HUD send: BMW guidance on or unknown, stepping aside",
        "HUD send: HUD_Terminal not connected", "HUD send: areas not read", "HUD send: OFF (command failed)", "HUD send: OFF (commands refused)",
        "HUD send: waiting for a standing car", "HUD send: test frame done, off until the next Connect"};
    if (why != g_hud_why) { g_hud_why = why; alog(t[why]); }
}
static int hud_code_ok() {
    for (unsigned i = 0; i < HF_N; ++i)
        if (hud_fnv((const unsigned char*)kHudFp[i].at, kHudFp[i].len) != kHudFp[i].fnv) { alog_val("HUD send: other code, off; item", (int)i); return 0; }
    unsigned long* u = (unsigned long*)HUD_SLOT_UNKNOWN; unsigned long* g = (unsigned long*)HUD_SLOT_GATE;
    if (*u != kHudFp[HF_UNKNOWN].at || *g != kHudFp[HF_GATE].at) { alog("HUD send: vtable entry differs, off"); return 0; }
    return 1;
}
static int hud_hook() {                                    /* HMI thread; once per process */
    if (g_hud_hooked) return g_hud_hooked > 0;
    g_hud_hooked = -1;
    if (!hud_code_ok()) return 0;
    unsigned long* u = (unsigned long*)HUD_SLOT_UNKNOWN; unsigned long* g = (unsigned long*)HUD_SLOT_GATE;
    *u = (unsigned long)&aap_hud_unknown; *g = (unsigned long)&hud_gate;   /* aligned stores */
    g_hud_hooked = 1; alog("HUD send: code checked, hooks in");
    return 1;
}
static void hud_unhook() {
    if (g_hud_hooked <= 0) return;
    *(unsigned long*)HUD_SLOT_UNKNOWN = kHudFp[HF_UNKNOWN].at; *(unsigned long*)HUD_SLOT_GATE = kHudFp[HF_GATE].at;
    g_hud_hooked = 0;
}
/* The function object used to address the HUD, 0 = not connected. HmiMain creates the proxy at the first call (only its HUD
 * settings page does that otherwise) and fills device and state from its own registry; it also announces itself to the local
 * MOST gateway, so the first commands wait (hud_send_tick). */
static char* hud_function() {
    char* p = (char*)((void* (*)(unsigned))kHudFp[HF_TERM].at)(0);
    if (!p || *(unsigned long*)p != HUD_VT_TERM || *(unsigned long*)(p + HUD_PX_SELECTION) != HUD_VT_SELECTION) return 0;
    char* fn = p + HUD_PX_SELECTION;
    unsigned dev = *(unsigned short*)(p + HUD_PX_DEVICE);
    if (*(char**)(fn + 20) != p || !*(void**)(p + HUD_PX_SINK) || *(int*)(p + HUD_PX_STATE) != 1 ||
        *(unsigned char*)(p + HUD_PX_BLOCK) != 0x82 || *(unsigned char*)(p + HUD_PX_BLOCK + 1) != 0 || dev != HUD_CAR_DEVICE) return 0;
    return fn;
}
/* 1 = HmiMain knows the speed and it is 0; unknown = 0. Reads only, HMI thread. */
static int hud_standing() {
    const char* s = (const char*)HUD_SPEEDSRV; int ok = 0;
    if (*(const unsigned long*)s != HUD_VT_SPEEDSRV) return 0;
    const char* v = *(const char* const*)(s + 24);
    if (!v) return 0;
    static const struct { int at; unsigned long vptr; } f[2] = {{HUD_CARSPEED, HUD_VT_CARSPEED}, {HUD_CARSPEED2, HUD_VT_CARSPEED2}};
    for (int i = 0; i < 2; ++i) {
        const char* p = v + f[i].at;
        if (*(const unsigned long*)p != f[i].vptr) return 0;
        if (*(const unsigned long*)(p + 100) == 0) continue;                                    /* not valid */
        if (*(const unsigned short*)(p + 124) != 0) return 0;
        ok = 1;
    }
    return ok;
}
static void hud_look() {                                   /* once per Connect: the channel's state for the log, read only */
    g_hud_off = 1;
    if (!g_hud_hooked && !hud_code_ok()) return;
    char* p = (char*)((void* (*)(unsigned))kHudFp[HF_TERM].at)(0);
    if (!p || *(unsigned long*)p != HUD_VT_TERM) { alog("HUD look: no HUD_Terminal proxy"); return; }
    alog_val("HUD look: device", *(unsigned short*)(p + HUD_PX_DEVICE)); alog_val("HUD look: instance", *(unsigned char*)(p + HUD_PX_BLOCK + 1));
    alog_val("HUD look: state (1 connected)", *(int*)(p + HUD_PX_STATE)); alog_val("HUD look: sink", *(void**)(p + HUD_PX_SINK) != 0);
    alog_val("HUD look: standing (speed known and 0)", hud_standing());
    alog_val("HUD look: a sender could address it", hud_function() != 0);
}
static int hud_send_cmd(char* fn, const HudCmd* c) {
    unsigned char* m = 0;
    if (!((int (*)(void*, void*, unsigned))kHudFp[HF_CREATE].at)(fn, &m, 6) || !m) return 0;
    *(unsigned short*)(m + 6) = c->fkt;
    typedef int (*Add)(void*, unsigned, unsigned, unsigned);
    int ok = ((Add)kHudFp[HF_ADD16].at)(m, (unsigned)c->d[0] << 8 | c->d[1], 0, 0xffff);
    for (unsigned i = 2; ok && i < c->len; ++i) ok = ((Add)kHudFp[HF_ADD8].at)(m, c->d[i], 0, 255);
    /* shortcut: a message that could not be filled is destroyed but its 40 bytes leak; we switch off right after */
    if (!ok) { ((void (*)(void*))kHudFp[HF_MSG_END].at)(m); return 0; }
    return ((int (*)(void*, void*))kHudFp[HF_SEND].at)(fn, m);   /* frees m */
}
static void hud_drop(int why) { g_hud_q.n = g_hud_q.at = g_hud_ack = 0; g_hud_st.shown = 0; g_hud_ready_ms = 0; hud_say(why); }   /* 3 s before the next command */
static void hud_failed() { hud_drop(5); if (++g_hud_fail >= 20) g_hud_off = 1; }   /* a frozen arrow is worse than none: every 3 s, one minute */
static int hud_bmw() {                                     /* 1 = BMW guides, 0 = not, -1 = unknown; set up by hud_probe_start after its own checks */
    const char* p = (const char*)g_hud_pr[0].fn;
    return !p || *(const unsigned long*)(p + 100) == 0 ? -1 : *(const unsigned long*)(p + 124) != 0;
}
static void hud_yield() {                                  /* what is on the HUD now is BMW's; 3 s for its late closing commands (review F1) */
    if (g_hud_st.shown) g_hud_tested = 1;
    g_hud_left = 0; hud_drop(2);
}
/* HMI thread, every auto_tick (250 ms while the AA display runs, and once more when it stops) */
static void hud_send_tick(int playing) {
    if (!g_hud_send || g_hud_off || !g_e61 || !g_aa_hud) return;
    if (g_hud_send == 2) { hud_look(); return; }
    if (!g_hud_ar_ok) { hud_say(4); return; }
    HudFrame f; int want = playing && g_aa_hud(&f.icon, f.dist, f.unit) && f.icon != HP_NONE;
    static long shown_ms = 0;
    if (g_hud_refused >= 3 || g_hud_fail) want = 0;        /* only take ours away, then off */
    int bmw = hud_bmw();
    if (bmw == 1) { hud_yield(); return; }
    if (bmw < 0) want = 0;                                 /* unknown: nothing new, ours goes */
    if (g_hud_ack && g_hud_good - g_hud_ack_good >= (unsigned)g_hud_ack && g_hud_refused == g_hud_ack_refused) {
        g_hud_ack = 0; if (g_hud_ack_clear) g_hud_left = 0;
    }
    if (g_hud_send == 3) {                                 /* test: one frame, standing only, 6 s */
        if (g_hud_st.shown && (!want || !hud_standing() || (unsigned long)(mono_ms() - shown_ms) >= 6000UL)) g_hud_tested = 1;
        if (g_hud_tested) { want = 0; if (!g_hud_left && g_hud_refused < 3 && !g_hud_fail) { g_hud_off = 1; hud_say(8); return; } }
        else if (want && !hud_standing()) { hud_say(7); return; }
    }
    if (!want && !g_hud_left) {
        hud_say(bmw < 0 ? 2 : 1);
        if (g_hud_refused >= 3 || g_hud_fail) { g_hud_off = 1; hud_say(g_hud_fail ? 5 : 6); }
        return;
    }
    if (!hud_hook()) { g_hud_off = 1; return; }
    char* fn = hud_function();
    if (!fn) { hud_drop(3); return; }
    if (!g_hud_ready_ms) g_hud_ready_ms = mono_ms();
    if ((unsigned long)(mono_ms() - g_hud_ready_ms) < 3000UL) return;                      /* let the new proxy get registered */
    if (g_hud_ack && g_hud_ack_clear == !want) {           /* car log: two answers per command, there by the next tick */
        if ((unsigned long)(mono_ms() - g_hud_ack_ms) >= 2000UL) hud_failed();
        return;
    }
    g_hud_ack = 0;
    if (want && !g_hud_st.shown) shown_ms = mono_ms();
    if (want) g_hud_left = 1; else g_hud_st.shown = 1;                                /* shown: also after a lost connection */
    if (!want) hud_update(&g_hud_q, &g_hud_st, &g_hud_ar, 0);                         /* also drops what was still queued */
    else if (g_hud_q.at >= g_hud_q.n) hud_update(&g_hud_q, &g_hud_st, &g_hud_ar, &f);
    if (want) hud_say(0);
    for (int i = 0; i < 14 && g_hud_q.at < g_hud_q.n; ++i, ++g_hud_q.at) {
        if (g_hud_q.at == g_hud_q.one && i + g_hud_q.one_n > 14) break;   /* never the new arrow with the old distance */
        if (g_hud_q.ack && g_hud_q.n - g_hud_q.at == g_hud_q.ack) {
            if (i) break;                                  /* a tick of its own: the answers to the others are in */
            g_hud_ack_good = g_hud_good; g_hud_ack_refused = g_hud_refused;
        }
        if (hud_bmw() == 1) { hud_yield(); return; }
        if (g_hud_q.bad || !hud_send_cmd(fn, &g_hud_q.c[g_hud_q.at])) { hud_failed(); return; }
    }
    if (g_hud_q.ack && g_hud_q.at >= g_hud_q.n) { g_hud_ack = g_hud_q.ack; g_hud_q.ack = 0; g_hud_ack_clear = !want; g_hud_ack_ms = mono_ms(); }
    static unsigned told = 0;
    unsigned sum = g_hud_good + g_hud_refused + g_hud_wired + g_hud_unwired;
    if (g_logs && sum - told >= 40) {
        told = sum; char b[128]; unsigned n = put_str(b, 0, "HUD send: accepted="); n = put_int(b, n, (int)g_hud_good);
        n = put_str(b, n, " refused="); n = put_int(b, n, (int)g_hud_refused); n = put_str(b, n, " written="); n = put_int(b, n, (int)g_hud_wired);
        n = put_str(b, n, " not written="); n = put_int(b, n, (int)g_hud_unwired); b[n] = 0; alog(b);
    }
}
/* Poll thread, once per Connect: the area numbers BMW's navigation got from this HUD, READ from its memory
 * (/proc/<pid>/as, O_RDONLY; as toolchain/src/hmipeek.c, which worked on this car). Nothing is written or stopped. */
static int hud_peek(int fd, unsigned long at, void* to, int n) { return lseek(fd, (long)at, 0) == (long)at && read(fd, to, (unsigned)n) == n; }
static int hud_maps_ok(int pid, volatile int* quit) {                       /* poll thread: ask pidin before searching that process */
    static char b[24576]; const char* out = "/tmp/aap_hud.mem";
    unsigned n = put_str(b, 0, "PATH=/bin:/usr/bin:/proc/boot:$PATH; pidin -p "); n = put_int(b, n, pid); n = put_str(b, n, " mem > /tmp/aap_hud.mem 2>&1"); b[n] = 0;
    unlink(out);
    int st = -1, done = 0, sh = spawnl(P_NOWAIT, "/bin/ksh", "ksh", "-c", b, (char*)0);
    if (sh <= 0) return 0;
    for (int i = 0; i < 100 && !*quit && !(done = waitpid(sh, &st, WNOHANG) == sh); ++i) { struct timespec t = {0, 100000000}; nanosleep(&t, 0); }
    int f = done && st == 0 ? open(out, 0) : -1, len = 0, r;
    if (f < 0) return 0;
    while (len < (int)sizeof b && (r = read(f, b + len, sizeof b - (unsigned)len)) > 0) len += r;
    close(f); unlink(out);
    return len < (int)sizeof b && hud_maps_safe(b, len);
}
static void hud_areas_read(volatile int* quit) {
    static unsigned char blk[4096], o[HUDR_SIZE];
    int fd = -1, ok = 0, pages = 0, nav = 0; unsigned long at = 0; long t0 = mono_ms();
    for (int pid = 2; pid < 128 && fd < 0; ++pid) {        /* started at boot: pid 27 in the car's pidin */
        char p[32]; unsigned n = put_str(p, 0, "/proc/"); n = put_int(p, n, pid); n = put_str(p, n, "/as"); p[n] = 0;
        int f = open(p, 0); if (f < 0) continue;
        ok = hud_peek(f, HUDC_CODE, o, 16);
        for (int i = 0; ok && i < 16; ++i) ok = o[i] == kHudcCode[i];
        if (ok) { fd = f; nav = pid; alog_val("HUD areas: navigation pid", pid); } else close(f);
    }
    if (fd < 0) { alog("HUD areas: navigation process not found"); return; }
    if (!hud_maps_ok(nav, quit)) { close(fd); alog("HUD areas: memory map unknown or hardware mapped in the range, not searched"); return; }
    /* the car had it at 0x0ba3528c (three reads, one session); shortcut: outside this range = not found = off */
    for (ok = 0, at = 0x09f18000UL; at < 0x14000000UL && !ok && !*quit; at += 4096) {
        if (!hud_peek(fd, at, blk, 4096)) continue;
        if (!(++pages & 63)) { struct timespec t = {0, 2000000}; nanosleep(&t, 0); }
        for (int i = 0; i < 4096 && !ok; i += 4)
            if (hud_w(blk + i) == HUDR_VP0 && hud_peek(fd, at + (unsigned)i, o, HUDR_SIZE) && hud_is_renderer(o)) { ok = 1; at += (unsigned)i; }
    }
    close(fd);
    char b[160]; unsigned n = put_str(b, 0, ok ? "HUD areas: object=" : "HUD areas: object not found, "); if (ok) n = put_int(b, n, (int)(at - 4096));
    n = put_str(b, n, " pages="); n = put_int(b, n, pages); n = put_str(b, n, " ms="); n = put_int(b, n, (int)(mono_ms() - t0));
    if (ok) {
        n = put_str(b, n, " kind="); n = put_int(b, n, o[HUDR_KIND]); n = put_str(b, n, " areas=");
        for (int k = HUDR_FRAME; k <= HUDR_ICON2; k += 4) { n = put_int(b, n, (int)hud_w(o + k)); b[n++] = ' '; }
    }
    b[n] = 0; alog(b);
    HudAreas a;
    if (ok && hud_areas_from(o, &a)) { g_hud_ar = a; g_hud_ar_ok = 1; }
    else alog("HUD areas: not usable, nothing will be sent");
}
static int iba_check(bmw::PluginApp* app) {
    if (g_iba_checked) return g_iba.ready;
    if (g_iba_tid == -1) g_iba_tid = pthread_self();
    g_iba_checked = 1;
    if (!iba_before("firmware check")) { iba_ui(app, "Wrong HMI thread"); return 0; }
    if (!iba_signatures()) { iba_ui(app, "Different HmiMain: not compatible"); return 0; }
    typedef void* (*Factory)(unsigned);
    typedef void (*Ctor)(void*);
    ((Ctor)iba_a(0x08201c58UL))(g_iba_target); g_iba_target_live = 1;
    g_iba_cm = ((Factory)iba_a(0x08b9d1b0UL))(0);
    g_iba_aux = ((Factory)iba_a(0x08b64d18UL))(38);
    g_iba_vcm = ((Factory)iba_a(0x08ce0fc4UL))(1);
    g_iba_sink = ((Factory)iba_a(0x08ce328cUL))(1);
    if (!(g_iba_cm && g_iba_aux && g_iba_vcm && g_iba_sink)) { iba_ui(app, "CIC video services missing"); return 0; }
    if (*(unsigned long*)iba_off(g_iba_cm, 0x6c8) != iba_a(0x0920cbbcUL) ||
        *(unsigned long*)iba_off(g_iba_vcm, 0x6c8) != iba_a(0x092276c0UL) ||
        *(unsigned long*)iba_off(g_iba_vcm, 0x760) != iba_a(0x0922767cUL) ||
        *(unsigned long*)iba_off(g_iba_aux, 0x1de4) != iba_a(kIbaSelectVtable) ||
        *(unsigned long*)iba_off(g_iba_sink, 0xa48) != iba_a(kIbaStartVtable)) { iba_ui(app, "Unexpected service layout"); return 0; }
#define IBA_LIST(p, o, f) if (!iba_list(p, o, (void*)&f)) { iba_ui(app, "Could not register listener"); return 0; }
    IBA_LIST(g_iba_cm, 0x754, iba_audio_ack)
    IBA_LIST(g_iba_cm, 0x6f4, iba_audio_err)
    IBA_LIST(g_iba_cm, 0x7ec, iba_release_ack)
    IBA_LIST(g_iba_cm, 0x78c, iba_release_err)
    IBA_LIST(g_iba_aux, 0x1e70, iba_file_ack)
    IBA_LIST(g_iba_aux, 0x1e04, iba_file_err)
    if (!iba_list(g_iba_aux, 0xde0, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0x748, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0x7c8, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0xc80, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0xb78, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0xbfc, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_vcm, 0x7f8, (void*)&iba_deck, 1)) { iba_ui(app, "Property subscription failed"); return 0; }
    IBA_LIST(g_iba_vcm, 0x754, iba_conn_ack)
    IBA_LIST(g_iba_vcm, 0x6f4, iba_conn_err)
    IBA_LIST(g_iba_vcm, 0x7ec, iba_disconn_ack)
    IBA_LIST(g_iba_vcm, 0x78c, iba_disconn_err)
    IBA_LIST(g_iba_sink, 0xad4, iba_start_ack)
    IBA_LIST(g_iba_sink, 0xa74, iba_start_err)
    IBA_LIST(g_iba_sink, 0xb6c, iba_stop_ack)
    IBA_LIST(g_iba_sink, 0xb0c, iba_stop_err)
#undef IBA_LIST
    hud_probe_start();                 /* hud-draw rc2: only with hud.txt on/test, read-only */
    g_iba.checked(); alog("CHECK_OK"); return 1;
}
static unsigned iba_handle() {
    typedef unsigned short (*Role)();
    unsigned h = ((((Role)iba_a(0x08d6ebbcUL))() & 0xffffU) << 4) | 0xf000U;
    return (h + (g_iba_sequence++ & 15U)) & 0xffffU;
}
static int iba_idle_sink() {
    typedef int (*Get)(void*, int*); int source = -1;
    if (!iba_before("read current video source")) return 0;
    typedef int (*ValidSource)(void*);
    if (!((ValidSource)iba_a(0x08d1ae64UL))(iba_off(g_iba_sink, 0xc80))) return 0;
    int rc = ((Get)iba_a(0x08ce4890UL))(iba_off(g_iba_sink, 0xc80), &source);
    alog_val("current source", source);
    int own = g_iba.result[IBA_CONNECT] == 1;
    if (!rc || (source != 0 && !(own && source == 8))) { iba_ui(g_app, "Video screen busy with another source"); return 0; }
    typedef int (*Valid)(void*);
    typedef int (*Table)(void*, int, int*);
    void* table = iba_off(g_iba_vcm, 0x7f8);
    if (!((Valid)iba_a(0x08d1ae64UL))(table)) return 0;
    int connected = -1;
    if (!((Table)iba_a(0x08ce160cUL))(table, 1, &connected) || connected != (own ? 8 : 0)) {
        /* car: connect ACK but table stays 0 until video starts; only that case continues */
        if (!(own && connected == 0 && source == 0)) { iba_ui(g_app, "Unexpected video table"); return 0; }
    }
    if (!own) g_iba_previous_source = source;
    return 1;
}
static int iba_rect_valid(unsigned offset) {
    typedef int (*Valid)(void*);
    return ((Valid)iba_a(0x08d1ae64UL))(iba_off(g_iba_sink, offset)) != 0;
}
static int iba_snapshot_rect() {
    if (!iba_before("snapshot rectangles")) return 0;
    if (!iba_rect_valid(0xb78) || !iba_rect_valid(0xbfc)) return 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        g_iba_rect[i][j] = ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j];
    return 1;
}
static int g_dsp_pid = 0;
static int g_dsp_attempted = 0;
/* Screen mode (Zoom Mode button), stored as files so it survives a CIC restart:
 *   none     -> 0 Normal:     picture centred (x 256..1216), CIC menu/arcs stay visible
 *   zoom.on  -> 1 Fullscreen: same size from x = 0, CIC menu layer hidden, rest black
 *   wide.on  -> 2 Stretched:  stretched to the full 1280 px width, CIC menu hidden
 * Built-in geometry (geom.txt is gone: the layout must match what libcicaa asks the
 * phone for, so a free text file only caused broken pictures). */
static int screen_mode() {
    if (file_exists(AAP_WIDE_ON)) return 2;
    return file_exists(AAP_ZOOM_ON) ? 1 : 0;
}
static void screen_mode_next() {
    int m = (screen_mode() + 1) % 3;
    unlink(AAP_ZOOM_ON); unlink(AAP_WIDE_ON);
    if (m) { int f = open(m == 1 ? AAP_ZOOM_ON : AAP_WIDE_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }
}
static void geom_load(short* g) {
    static const short def[3][8] = {AAP_GEOM_NORMAL, AAP_GEOM_FULLSCREEN, AAP_GEOM_STRETCHED};
    static const short e61[3][8] = {AAP_GEOM_E61_NORMAL, AAP_GEOM_E61_WIDE, AAP_GEOM_STRETCHED};
    int m = screen_mode();
    for (int i = 0; i < 8; ++i) g[i] = def[m][i];
    if (g_e61) {
        /* v2 E61: the geometry follows the layout the running session announced to the phone
           (cicaa_layout = UI height): 270 -> 8:3 UI on the full 1280x480; 360 -> Normal
           (centred; also after Zoom -> Fullscreen until the next Connect) or Stretched. */
        int ui_h = g_aa_layout ? g_aa_layout() : 360;
        int k = ui_h == 480 - AAP_WIDE_MARGIN_H ? 1 : m == 2 ? 2 : 0;
        for (int i = 0; i < 8; ++i) g[i] = e61[k][i];
    }
    /* geom.txt (optional, e.g. with video.txt on an E60) replaces the built-in geometry */
    int f = open(AAP_GEOM_TXT, 0);
    if (f < 0) return;
    char b[80]; int n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return;
    b[n] = 0; int k = 0, v = 0, neg = 0, in = 0; short t[8];
    for (int i = 0; i <= n && k < 8; ++i) {
        char c = b[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); in = 1; }
        else if (c == '-' && !in) neg = 1;
        else if (in) { t[k++] = (short)(neg ? -v : v); v = 0; neg = 0; in = 0; }
    }
    if (k == 8) for (int i = 0; i < 8; ++i) g[i] = t[i];
}
static int iba_apply_geometry(bmw::PluginApp*) {
    /* The BMW DVD service never publishes norm/format here (we feed the DSP ourselves):
     * native PAL geometry is the fallback if the scaler refuses the AA rectangle. */
    typedef void* (*Factory)(); typedef int (*Geometry)(void*, short, short, short, short*);
    if (!iba_before("geometry")) return 0;
    void* defs = ((Factory)iba_a(0x08938a00UL))(); if (!defs) return 0;
    short native[2][4];
    int ok = ((Geometry)iba_a(0x08938b60UL))(defs, 1, 0, 0, native[0]) && ((Geometry)iba_a(0x08938b60UL))(defs, 2, 0, 0, native[1]);
    short g[8]; geom_load(g);
    typedef int (*Rect)(void*, short, short, short, short);
    int okin = ((Rect)iba_a(0x08ce4408UL))(iba_off(g_iba_sink, 0xb78), g[0], g[1], g[2], g[3]);
    int okout = okin && ((Rect)iba_a(0x08ce464cUL))(iba_off(g_iba_sink, 0xbfc), g[4], g[5], g[6], g[7]);
    if (!okout) {
        alog("AA geometry refused -> native DVD window");
        if (!ok) return 0;
        if (!((Rect)iba_a(0x08ce4408UL))(iba_off(g_iba_sink, 0xb78), native[0][0], native[0][1], native[0][2], native[0][3])) return 0;
        if (!((Rect)iba_a(0x08ce464cUL))(iba_off(g_iba_sink, 0xbfc), native[1][0], native[1][1], native[1][2], native[1][3])) return 0;
    }
    return 1;
}
/* 1 = route ours, 0 = not readable yet, -1 = taken by another client (reverse camera...). */
static int iba_route_state(bmw::PluginApp* app) {
    typedef int (*Valid)(void*); typedef int (*Get)(void*, int*); typedef int (*Table)(void*, int, int*);
    void* src = iba_off(g_iba_sink, 0xc80); void* table = iba_off(g_iba_vcm, 0x7f8);
    if (!((Valid)iba_a(0x08d1ae64UL))(src) || !((Valid)iba_a(0x08d1ae64UL))(table)) { iba_ui(app, "Waiting for video route"); return 0; }
    int current = -1, connection = -1;
    if (!((Get)iba_a(0x08ce4890UL))(src, &current) || !((Table)iba_a(0x08ce160cUL))(table, 1, &connection)) return 0;
    int own_table_lag = connection == 0 && g_iba.result[IBA_CONNECT] == 1;
    if ((current != 0 && current != 8) || (connection != 8 && !own_table_lag)) { iba_ui(app, "Video route changed by another client"); return -1; }
    return 1;
}
static int iba_route_ours(bmw::PluginApp* app) { return iba_route_state(app) == 1; }
/* upstream-1218 (josemalm32 fix/issue31-reverse-teardown 7889765): set during a teardown once another
   client owns sink 1: our stop/disconnect are moot and the saved source must NOT be written back over theirs. */
static int g_iba_route_lost = 0;
static int iba_restore_sink(bmw::PluginApp* app) {
    if (!g_iba_source_changed) return 1;
    if (g_iba_route_lost) { g_iba_source_changed = 0; alog("sink owned by another client -> no restore"); return 1; }
    if (g_iba_restore_failed) { iba_ui(app, "Video restore failed; restart the CIC"); return 0; }
    typedef int (*SetSource)(void*, int, unsigned char);
    typedef int (*Rect)(void*, short, short, short, short);
    if (!g_iba_restore_sent) {
        if (!iba_route_ours(app)) return 0;
        if (!iba_before("restore sink")) return 0;
        g_iba_restore_sent = 1;
        for (unsigned i = 0; i < 2; ++i) {
            short* r = g_iba_rect[i];
            if (!((Rect)(i ? iba_a(0x08ce464cUL) : iba_a(0x08ce4408UL)))(iba_off(g_iba_sink, i ? 0xbfc : 0xb78), r[0], r[1], r[2], r[3])) { g_iba_restore_failed = 1; return 0; }
        }
        if (!((SetSource)iba_a(0x08ce48e0UL))(iba_off(g_iba_sink, 0xc80), g_iba_previous_source, 0)) { g_iba_restore_failed = 1; return 0; }
    }
    typedef int (*Get)(void*, int*); int source = -1;
    int rc = ((Get)iba_a(0x08ce4890UL))(iba_off(g_iba_sink, 0xc80), &source);
    if (!rc || source != g_iba_previous_source || !iba_rect_valid(0xb78) || !iba_rect_valid(0xbfc)) return 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        if (g_iba_rect[i][j] != ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j]) return 0;
    g_iba_source_changed = 0; alog("sink restored"); return 1;
}
/* cicaalive feeds the DM642 from its own process (never decoded in HmiMain). */
static int live_spawn() {
    unlink(AAP_STOP);
    if (!iba_before("spawn cicaalive")) return 0;
    g_dsp_pid = spawnl(P_NOWAIT, AAP_LIVE, AAP_LIVE, "live", g_logs ? AAP_LOGDIR "/cicaalive.log" : "", (char*)0);
    alog_val("cicaalive pid", g_dsp_pid);
    if (g_dsp_pid <= 0) { g_dsp_pid = 0; return 0; }
    return 1;
}
static int live_prepare(bmw::PluginApp* app) {
    if (!g_dsp_attempted) {
        g_dsp_attempted = 1;
        if (!live_spawn()) { g_iba.failed = 1; iba_ui(app, "Could not start cicaalive"); return 0; }
        return 0;   /* next tick shows the layer */
    }
    if (!g_dsp_pid) return 0;
    int status = 0; int r = waitpid(g_dsp_pid, &status, WNOHANG);
    int error = r < 0 ? errno : 0;
    if (r == 0) return 1;
    if (r < 0 && error != ECHILD) { if (error != EINTR) g_iba.failed = 1; return 0; }
    g_dsp_pid = 0; g_iba.failed = 1; iba_ui(app, "cicaalive ended before showing video"); return 0;
}
static int live_reap() {
    if (!g_dsp_pid) return 1;
    int f = open(AAP_STOP, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f);
    int st = 0; int r = waitpid(g_dsp_pid, &st, WNOHANG);
    int error = r < 0 ? errno : 0;
    if (r < 0 && error != ECHILD) return 0;
    if (r == g_dsp_pid || r < 0) { g_dsp_pid = 0; alog_val("cicaalive exit status", st); return 1; }
    return 0;
}
/* The HMI menu (cid 256) sits above the video layer (cid 28): give the logical layer
 * whose cid is 256 alpha 0 while AA is shown (HMI then composes cid 28 only). */
typedef int (*LmgrShow)(int*, int, int);
static LmgrShow g_lmgr_show = 0;
static int g_menu_hidden = 0, g_menu_idx = -1, g_menu_hold_on = 0, g_menu_reasserts = 0;
static unsigned char g_menu_saved = 255;
static long g_menu_last = 0;
static int text_ptr(unsigned long v) { return v >= 0x08000000UL && v < 0x09000000UL; }
static LmgrShow lmgr_show_fn() {
    if (g_lmgr_show) return g_lmgr_show;
    void* h = dlopen("libproject_qnxapp_collect_srvlayermanager_client.so", 2);
    if (!h) h = dlopen("/usr/lib/libproject_qnxapp_collect_srvlayermanager_client.so", 2);
    if (h) g_lmgr_show = (LmgrShow)dlsym(h, "lmgrShowDisplayables");
    return g_lmgr_show;
}
static int menu_find_layer() {
    if (!g_iba_mgr) return -1;
    for (int i = 0; i < 28; i++) {
        unsigned char* e = (unsigned char*)g_iba_mgr + 16 * i;
        void* obj = *(void**)(e + 12); int cid = -1;
        if (obj) {
            unsigned long* vt = *(unsigned long**)obj;
            if (text_ptr((unsigned long)vt) || ((unsigned long)vt >= 0x09000000UL && (unsigned long)vt < 0x0a000000UL))
                if (text_ptr(vt[17])) { typedef int (*Cid)(void*); cid = ((Cid)vt[17])(obj); }
        }
        if (cid == 256) return i;
    }
    return -1;
}
static void menu_hide_for_video() {
    g_menu_hidden = 1; g_menu_idx = -1; g_menu_hold_on = 0;
    if (g_iba_mgr) {
        int i = menu_find_layer();
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        unsigned sa = lmgr_set_slot();
        if (i >= 0 && vt[sa] == iba_a(0x08af0210UL) && vt[sa + 1] == iba_a(0x08af0278UL)) {
            typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
            typedef void (*SetAlpha)(void*, unsigned, unsigned);
            unsigned char a = 255; if (((GetAlpha)vt[sa + 1])(g_iba_mgr, (unsigned)i, &a)) g_menu_saved = a;
            ((SetAlpha)vt[sa])(g_iba_mgr, (unsigned)i, 0); g_menu_idx = i;
        }
    }
    LmgrShow f = lmgr_show_fn();
    if (f) { int cids[1] = {28}; f(cids, 1, 0); }
    if (g_menu_idx < 0) g_menu_hold_on = 1;   /* fallback: re-assert every 500 ms */
    alog_val("menu layer hidden, index (-1 = lmgrShow fallback)", g_menu_idx);
}
static void menu_hold(long now) {
    if (!g_menu_hidden || !g_menu_hold_on || !g_lmgr_show || now - g_menu_last < 500) return;
    g_menu_last = now; int cids[1] = {28}; g_lmgr_show(cids, 1, 0); g_menu_reasserts++;
}
static void menu_restore() {
    if (!g_menu_hidden) return;
    g_menu_hidden = 0;
    if (g_menu_idx >= 0 && g_iba_mgr) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lmgr_set_slot()])(g_iba_mgr, (unsigned)g_menu_idx, g_menu_saved); g_menu_idx = -1;
    }
    LmgrShow f = lmgr_show_fn();
    if (f && g_menu_hold_on) { int cids[1] = {256}; f(cids, 1, 0); }
    g_menu_reasserts = 0; g_menu_last = 0; g_menu_hold_on = 0;
}
/* Geometry hold + fade-in (HMI thread, every auto_tick ~250 ms while the layer is on).
 * Car finding: right after StartVideo the DVD service sets the sink rectangles back to
 * its own PAL window, sometimes several times during the first second ("full screen for
 * a moment, then the small PAL window"). So the rectangles are compared with what we saw
 * last time and our geometry is applied again whenever someone changed them. The layer
 * is made visible after 4 ticks without a correction, at the latest after 12 ticks. */
static short g_geo_seen[2][4];
static int g_geo_stable = 0, g_geo_ticks = 0, g_geo_visible = 0;
static void geo_read(short r[2][4]) {
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        r[i][j] = ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j];
}
static void picture_hide() {                                /* at once; the normal stop follows (cicaalive needs ~0.5 s to end) */
    if (!g_iba_layer || !g_iba_mgr) return;
    unsigned long* vt = *(unsigned long**)g_iba_mgr;
    typedef void (*SetAlpha)(void*, unsigned, unsigned);
    ((SetAlpha)vt[lmgr_set_slot()])(g_iba_mgr, 26, 0);
    menu_restore();
}
static void geometry_hold(bmw::PluginApp* app) {
    if (!g_iba_layer || !g_iba_sink || !g_iba_mgr) {
        for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) g_geo_seen[i][j] = 0;
        g_geo_stable = g_geo_ticks = g_geo_visible = 0;
        return;
    }
    short cur[2][4]; geo_read(cur);
    int changed = 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) if (cur[i][j] != g_geo_seen[i][j]) changed = 1;
    if (changed) { g_geo_stable = 0; iba_apply_geometry(app); geo_read(g_geo_seen); }
    ++g_geo_ticks; ++g_geo_stable;
    if (!g_geo_visible && !g_iba.stopping && !view_in_front() && (g_geo_stable >= 4 || g_geo_ticks >= 12)) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lmgr_set_slot()])(g_iba_mgr, 26, 255);
        g_geo_visible = 1; alog("video layer visible");
    }
}
/* One step of the native flow (HMI thread only). */
static void iba_do(bmw::PluginApp* app, int stopping) {
    if (pthread_self() != g_iba_tid) { iba_ui(app, "Action outside the HMI thread"); return; }
    if (!g_iba.ready) { if (!stopping) iba_check(app); return; }
    if (g_iba_suspended) { iba_ui(app, "Callback outside the HMI thread"); return; }
    g_iba.expire(mono_ms());
    if (stopping) g_iba.stopping = 1;
    IbaOp op = g_iba.next();
    if (g_iba.stopping && op == IBA_FAILED && iba_route_state(app) == -1 &&
        (g_iba.settle_taken(IBA_STOP) | g_iba.settle_taken(IBA_DISCONNECT))) {
        g_iba_route_lost = 1; alog("route taken by another client -> close counted as done");
        op = g_iba.next();
    }
    if (g_iba.stopping && (op == IBA_DISCONNECT || op == IBA_RELEASE || op == IBA_DONE) && !iba_restore_sink(app)) return;
    if (op >= IBA_WAIT) return;
    if (op == IBA_AUDIO) {
        if (!file_exists(AAP_LIVE)) { iba_ui(app, "cicaalive missing (reinstall)"); return; }
        if (!iba_idle_sink()) return;
        if (!iba_snapshot_rect()) return;
    }
    if (op == IBA_SHOW) {
        unsigned long layer_users = *(unsigned long*)iba_a(0x091fda28UL);
        if (layer_users != 0) {
            alog_val("video layer counter", (int)layer_users);
            if (!(g_iba_profile && (g_iba_profile->flags & IBA_F_LAYER_COUNT_UNSURE))) { g_iba.failed = 1; iba_ui(app, "Video layer busy with another client"); return; }
        }
        if (!iba_route_ours(app)) return;
        if (!live_prepare(app)) return;
        if (!iba_apply_geometry(app)) return;
        if (!iba_before("show layer26")) return;
        typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
        if (!draw) { g_iba.failed = 1; return; }
        unsigned long* vt = *(unsigned long**)draw;
        if (vt[20] != iba_a(kIbaLayerManagerGetter)) { g_iba.failed = 1; return; }
        typedef void* (*Manager)(void*); g_iba_mgr = ((Manager)vt[20])(draw);
        if (!g_iba_mgr) { g_iba.failed = 1; return; }
        vt = *(unsigned long**)g_iba_mgr;
        unsigned sa = lmgr_set_slot();
        if (vt[sa] != iba_a(0x08af0210UL) || vt[sa + 1] != iba_a(0x08af0278UL)) { g_iba.failed = 1; iba_ui(app, "Unexpected layer manager"); return; }
        typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
        if (!((GetAlpha)vt[sa + 1])(g_iba_mgr, 26, &g_iba_alpha)) { g_iba.failed = 1; return; }
        g_iba.issue(op, 0, mono_ms());
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        /* Layer 26 starts transparent; geometry_hold() makes it visible once the CIC has
           stopped changing the rectangles (no flash of a wrong-sized picture). */
        ((SetAlpha)vt[sa])(g_iba_mgr, 26, 0);
        typedef void (*Enable)(int); ((Enable)iba_a(kLayerHelper))(1); g_iba_layer = 1;
        g_iba.ack(op, 0, 1);
        /* Normal keeps the CIC menu visible (E9x: our AA page is open). E61 (no AA page): the
           plugin page would cover the picture -> always hidden. v1 car: Normal + Logging ON
           -> "the plugin page stays, no picture" in every session. */
        if (screen_mode() != 0 || g_e61) menu_hide_for_video();
        return;
    }
    if (g_iba.stopping && !live_reap()) return;
    /* v3.1: the speech route 0x31 displaces C4; give it back first, then release C4 */
    if (op == IBA_RELEASE && (g_mic_up ? mic_up_stop_wait() : mic_route_busy())) return;   /* the video is already given back */
    int route = op == IBA_STOP ? iba_route_state(app) : 1;
    if (route == 0) return;
    if (op == IBA_STOP && g_iba_layer) {
        if (!iba_before("hide layer26")) return;
        menu_restore();
        typedef void (*Enable)(int); ((Enable)iba_a(kLayerHelper))(0); g_iba_layer = 0;
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lmgr_set_slot()])(g_iba_mgr, 26, g_iba_alpha);
    }
    if (route == -1) {   /* issue 31: the sink is no longer ours; nothing to stop there */
        g_iba_route_lost = 1;
        if (g_iba.skip(op, mono_ms())) alog("route taken by another client -> skip stop video");
        return;
    }
    if (op == IBA_START && (!iba_idle_sink() || !iba_snapshot_rect())) return;
    if (!iba_before(kIbaNames[op])) return;
    unsigned h = iba_handle();
    if (!g_iba.issue(op, h, mono_ms())) return;
    int rc = 0;
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    typedef int (*VideoConnection)(void*, unsigned short, int, int);
    typedef int (*SinkRun)(void*, unsigned short);
    if (op == IBA_AUDIO) rc = ((Connection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), (unsigned short)h, 0xc4);
    else if (op == IBA_RELEASE) rc = ((Connection)iba_a(0x08b9d460UL))(iba_off(g_iba_cm, 0x760), (unsigned short)h, 0xc4);
    else if (op == IBA_CONNECT) rc = ((VideoConnection)iba_a(0x08ce111cUL))(iba_off(g_iba_vcm, 0x6c8), (unsigned short)h, 8, 1);
    else if (op == IBA_DISCONNECT) rc = ((VideoConnection)iba_a(0x08ce135cUL))(iba_off(g_iba_vcm, 0x760), (unsigned short)h, 8, 1);
    else if (op == IBA_START) {
        typedef int (*SetSource)(void*, int, unsigned char);
        g_iba_source_changed = 1;
        rc = ((SetSource)iba_a(0x08ce48e0UL))(iba_off(g_iba_sink, 0xc80), 8, 0);
        if (rc) rc = ((SinkRun)iba_a(0x08ce40e4UL))(iba_off(g_iba_sink, 0xa48), (unsigned short)h);
    } else if (op == IBA_STOP) rc = ((SinkRun)iba_a(0x08ce42c0UL))(iba_off(g_iba_sink, 0xae0), (unsigned short)h);
    alog_val(kIbaNames[op], rc);
    if (!rc) g_iba.ack(op, h, 0);
}
static void iba_restart() {
    if (g_dsp_pid || g_iba_layer || g_iba_source_changed || g_iba_restore_failed || g_iba_suspended) return;
    if (!g_iba.restart()) return;
    g_iba_restore_sent = 0; g_iba_previous_source = 0; g_dsp_attempted = 0; g_iba_route_lost = 0;
}

/* HmiMain services are per thread: every native step is queued to the HMI ProcUnit
 * of the thread that ran plugin create, through the factory executor (as IBA does). */
static void* g_iba_pu = 0;
static int g_iba_marshal_ok = 0;
static volatile int g_iba_pending = 0, g_iba_hud_only = 0;    /* hud_only: the queued tick is hud_bg_post()'s */
static unsigned long g_iba_queue_mtx[16];
static int g_iba_queue_ready = 0;
static unsigned long g_iba_epoch = 0;
static unsigned long g_iba_run[16];
static void iba_run_noop(void*) {}
static unsigned long g_iba_run_vt[12];
static const unsigned long kExecVptr = 0x0922d2b8UL, kExecLoop = 0x08d5fce4UL;
typedef void* (*IbaCurrentPU)();
static void iba_capture_pu() {
    if (!iba_profile_select()) return;
    void* pu = ((IbaCurrentPU)iba_a(0x08d5c528UL))();
    if (!pu) return;
    unsigned long* ex = *(unsigned long**)iba_exec(pu);
    if ((unsigned long)ex != iba_a(kExecVptr) || ex[5] != iba_a(kExecLoop)) return;
    g_iba_pu = pu; g_iba_marshal_ok = 1;
}
static void iba_cb(void* epoch, int, void* runnable) {
    pthread_mutex_lock(g_iba_queue_mtx);
    if ((unsigned long)epoch != g_iba_epoch || auto_is_shutdown()) { g_iba_pending = 0; pthread_mutex_unlock(g_iba_queue_mtx); return; }
    pthread_mutex_unlock(g_iba_queue_mtx);
    int pu_ok = pthread_self() == g_hmi_tid && runnable == (void*)g_iba_run && ((IbaCurrentPU)iba_a(0x08d5c528UL))() == g_iba_pu;
    if (!pu_ok) { g_iba_msg = "HMI thread not verified"; auto_fail_control("CIC thread not verified."); }
    else { g_iba_tid = pthread_self(); if (g_iba_hud_only) hud_send_tick(1); else auto_tick(g_app); }
    pthread_mutex_lock(g_iba_queue_mtx); g_iba_pending = 0; pthread_mutex_unlock(g_iba_queue_mtx);
}
static int iba_queue(int hud_only = 0) {
    if (!g_iba_marshal_ok || !g_iba_queue_ready) return 0;
    pthread_mutex_lock(g_iba_queue_mtx);
    if (g_iba_pending) { pthread_mutex_unlock(g_iba_queue_mtx); return 0; }
    for (unsigned i = 0; i < 16; ++i) g_iba_run[i] = 0;
    for (unsigned i = 0; i < 12; ++i) g_iba_run_vt[i] = (unsigned long)&iba_run_noop;
    g_iba_run[0] = (unsigned long)g_iba_run_vt;
    g_iba_pending = 1; g_iba_hud_only = hud_only;
    typedef int (*Add)(void*, void*, void*, int, void*);
    int id = ((Add)iba_a(0x08d5f9a4UL))(iba_exec(g_iba_pu), (void*)g_iba_epoch, (void*)&iba_cb, 0, (void*)g_iba_run);
    if (id == -1) g_iba_pending = 0;
    pthread_mutex_unlock(g_iba_queue_mtx);
    return id != -1;
}

/* ---------------- automatic flow (start -> playing -> stop) ---------------- */
#include "auto_player.h"
static unsigned long g_auto_mtx[16];
static int g_auto_ready = 0, g_auto_shutdown = 1, g_auto_worker = 0, g_auto_joinable = 0, g_auto_tid = 0;
static int g_auto_command = 0, g_auto_need_tick = 0, g_auto_abort = 0;
static char g_auto_text[160];
static AutoPlayer g_auto_player;
static int auto_is_shutdown() {
    if (!g_auto_ready) return 1;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_shutdown; pthread_mutex_unlock(g_auto_mtx); return v;
}
static int auto_busy_control() {
    if (!g_auto_ready) return 0;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_worker; pthread_mutex_unlock(g_auto_mtx); return v;
}
static void auto_publish(const char* s) {
    pthread_mutex_lock(g_auto_mtx);
    int changed = !str_eq(g_auto_text, s);
    copy_str(g_auto_text, s, sizeof g_auto_text);
    pthread_mutex_unlock(g_auto_mtx);
    if (changed) alog(s);
}
static void auto_fail_control(const char* s) {
    pthread_mutex_lock(g_auto_mtx); g_auto_abort = 1; g_auto_need_tick = 0; g_auto_command = 0; pthread_mutex_unlock(g_auto_mtx);
    auto_publish(s);
}
static int auto_pending() {
    pthread_mutex_lock(g_iba_queue_mtx); int p = g_iba_pending; pthread_mutex_unlock(g_iba_queue_mtx); return p;
}
struct NativeBackend {
    bmw::PluginApp* app;
    explicit NativeBackend(bmw::PluginApp* a) : app(a) {}
    IbaState& state() { return g_iba; }
    bool held() { return g_dsp_pid || g_iba_layer || g_iba_source_changed || g_iba.owns_resources() || g_iba.pending() || mic_up_stop_wait(); }
    bool busy() { return held() || g_iba_restore_failed || g_iba_suspended; }
    bool unlimited() { return true; }
    bool preflight(int) { if (!file_exists(AAP_LIVE)) { message("cicaalive not installed."); return false; } return true; }
    void select(int) {}
    void prepare() { iba_check(app); }
    bool restart() { iba_restart(); return g_iba.untouched() != 0; }
    void step(int stopping, long) { iba_do(app, stopping); }
    const char* last_message() { return g_iba_msg[0] ? g_iba_msg : "Could not complete the operation."; }
    void message(const char* s) {
        /* AA video on screen -> open our TerminalUI page (iDrive keys come to us). */
        if (str_eq(s, "Player started.")) {
            g_live_disp = 1; g_live_disp_ms = mono_ms(); alog("display ON");
            if (tui_allowed()) { g_tui_opened = 1; app->triggerEvent(EVENT_OPEN_AA); }
            else alog("E61: no AA page; plugin page stays under the picture (menu layer hidden)");
        }
        else if (g_live_disp && (str_eq(s, "Stopped.") || str_eq(s, "Error; resources released.") || str_eq(s, "Stopping and releasing resources..."))) {
            g_live_disp = 0; alog("display OFF");
            if (g_live_user && g_tui_opened) app->triggerEvent(EVENT_MAIN);
            g_tui_opened = 0;
        }
        auto_publish(s);
    }
    int helper_status() {
        if (!g_dsp_pid) return 2;
        int st = 0; int r = waitpid(g_dsp_pid, &st, WNOHANG); int error = r < 0 ? errno : 0;
        if (r == 0) return 0;
        if (r < 0 && error != ECHILD) return 0;
        g_dsp_pid = 0; alog_val("cicaalive exit", st);
        return r < 0 || st != 0 ? 2 : 1;
    }
};
static void auto_tick(bmw::PluginApp* app) {
    pthread_mutex_lock(g_auto_mtx);
    int command = g_auto_command; g_auto_command = 0; int abort = g_auto_abort;
    pthread_mutex_unlock(g_auto_mtx);
    NativeBackend b(app); long now = mono_ms();
    if (command == 1) mic_route_reset();         /* v3.1: new display, no route left from before */
    if (!abort) mic_tick(g_auto_player.phase == AUTO_PLAYING, g_auto_player.phase == AUTO_STOPPING || g_iba.stopping || command == 4);
    if (abort) { g_auto_player.phase = AUTO_BLOCKED; auto_publish("CIC not responding; restart the CIC."); }
    else {
        int view = (command == 1 || g_auto_player.phase == AUTO_STARTING || g_auto_player.phase == AUTO_PLAYING) && view_guard();
        if (view) { picture_hide(); if (g_auto_player.active()) g_auto_player.stop(b, now); }
        else if (command == 1) g_auto_player.begin(b, 0, now);
        else if (command == 4) g_auto_player.stop(b, now);
        g_auto_player.tick(b, now);
    }
    menu_hold(mono_ms());
    if (g_aa_event) {   /* v4.5.2: "AAEV ..." markers (IDR request + reason, phone video stop/start) */
        for (int k = 0; k < 8; ++k) { const char* e = g_aa_event(); if (!e) break; if (g_logs) alog(e); }
    }
    geometry_hold(app);
    hud_send_tick(!abort && (g_auto_player.phase == AUTO_PLAYING || g_hud_bg));   /* hud-send: no-op without hud.txt "send" */
    pthread_mutex_lock(g_auto_mtx);
    g_auto_need_tick = !g_auto_abort && g_auto_player.active();
    pthread_mutex_unlock(g_auto_mtx);
}
static void* auto_worker(void*) {
    struct timespec pause = {0, 250000000}; long waiting = 0; int queue_failed = 0;
    for (;;) {
        pthread_mutex_lock(g_auto_mtx); int shutdown = g_auto_shutdown, need = g_auto_need_tick || g_auto_command; pthread_mutex_unlock(g_auto_mtx);
        int finish = shutdown;
        if (!shutdown && !need && !auto_pending()) finish = 1;
        if (!finish && auto_pending()) {
            if (!waiting) waiting = mono_ms();
            if ((unsigned long)(mono_ms() - waiting) > 15000UL) {
                pthread_mutex_lock(g_auto_mtx); g_auto_abort = 1; g_auto_need_tick = 0; g_auto_command = 0; pthread_mutex_unlock(g_auto_mtx);
                auto_publish("CIC not responding."); finish = 1;
            }
        } else if (!finish) {
            waiting = 0;
            if (!iba_queue()) { if (++queue_failed >= 4) { auto_publish("Cannot communicate with the CIC."); finish = 1; } }
            else queue_failed = 0;
        }
        if (finish) {
            pthread_mutex_lock(g_auto_mtx);
            if (!g_auto_shutdown && g_auto_command) { g_auto_abort = 0; g_auto_need_tick = 1; waiting = 0; queue_failed = 0; }
            else { g_auto_worker = 0; pthread_mutex_unlock(g_auto_mtx); return 0; }
            pthread_mutex_unlock(g_auto_mtx);
        } else nanosleep(&pause, 0);
    }
}
/* Poll thread, 4 times a second, only with "bg": while no display worker posts ticks, post a HUD-only one if there is guidance to
 * show or something of ours to take away. At most one is pending. The worker is not kept alive for this: a start is dropped then. */
static void hud_bg_post() {
    int v[4]; char d[12], u[4];
    if (!g_hud_bg || g_hud_send != 1 || g_hud_off || !g_aa_hud) return;
    pthread_mutex_lock(g_auto_mtx); int busy = g_auto_worker || g_auto_abort || g_auto_shutdown; pthread_mutex_unlock(g_auto_mtx);
    if (!busy && (g_hud_left || g_aa_hud(v, d, u))) iba_queue(1);
}
/* "bg": a tick can still be queued when HmiMain unloads the plugin. It does nothing any more, but its code must stay: one reference
 * more, taken once at Connect. 0 = that is not this copy (or the symbol is not ours): no "bg" then. */
extern "C" { struct CicPluginAppInfo; extern CicPluginAppInfo pluginAppInfo; }
static int hud_bg_pinned() {
    static int ok = -1;
    if (ok < 0) { void* h = dlopen(AAP_PLUGIN_SO, 2); ok = h && dlsym(h, "pluginAppInfo") == (void*)&pluginAppInfo; alog_val("HUD bg: plugin kept loaded, same copy", ok); }
    return ok;
}
/* command 1 = start display, 4 = stop display */
static void auto_request(int command) {
    if (!g_auto_ready || auto_is_shutdown()) return;
    int previous = 0;
    pthread_mutex_lock(g_auto_mtx);
    if (g_auto_worker) {
        if (command == 4) { g_auto_command = 4; g_auto_abort = 0; }
        pthread_mutex_unlock(g_auto_mtx);
        return;
    }
    if (g_auto_joinable) { previous = g_auto_tid; g_auto_joinable = 0; }
    g_auto_worker = 1; g_auto_command = command; g_auto_need_tick = 1; g_auto_abort = 0;
    pthread_mutex_unlock(g_auto_mtx);
    if (previous) pthread_join(previous, 0);
    pthread_mutex_lock(g_auto_mtx);
    int rc = pthread_create(&g_auto_tid, 0, &auto_worker, 0);
    if (rc) { g_auto_worker = 0; g_auto_need_tick = 0; g_auto_command = 0; }
    else g_auto_joinable = 1;
    pthread_mutex_unlock(g_auto_mtx);
}
static void auto_runtime_init() {
    if (!g_auto_ready) g_auto_ready = pthread_mutex_init(g_auto_mtx, 0) == 0;
    if (!g_iba_queue_ready) g_iba_queue_ready = pthread_mutex_init(g_iba_queue_mtx, 0) == 0;
    if (!g_auto_ready || !g_iba_queue_ready) return;
    pthread_mutex_lock(g_iba_queue_mtx); ++g_iba_epoch; if (!g_iba_epoch) ++g_iba_epoch; pthread_mutex_unlock(g_iba_queue_mtx);
    pthread_mutex_lock(g_auto_mtx); g_auto_shutdown = 0; g_auto_worker = 0; g_auto_command = 0; g_auto_need_tick = 0; g_auto_abort = 0; g_auto_text[0] = 0; pthread_mutex_unlock(g_auto_mtx);
    g_auto_player.reset();
}
static void auto_runtime_shutdown() {
    if (!g_auto_ready) return;
    pthread_mutex_lock(g_auto_mtx); g_auto_shutdown = 1; int tid = g_auto_joinable ? g_auto_tid : 0; g_auto_joinable = 0; pthread_mutex_unlock(g_auto_mtx);
    if (tid && tid != pthread_self()) pthread_join(tid, 0);
}

/* ======================= AA session ======================= */
/* Patched DSP image linked once per boot (RAM link; a CIC reboot restores stock). */
static int dsp_patch_ensure() {
    int pid = spawnl(P_NOWAIT, AAP_DSPLOAD, AAP_DSPLOAD, "linked", AAP_DSP_IMG, (char*)0);
    int st = -1;
    if (pid > 0) { for (int i = 0; i < 40 && waitpid(pid, &st, WNOHANG) != pid; ++i) { struct timespec t = {0, 50000000}; nanosleep(&t, 0); } }
    if (pid > 0 && st == 0) { alog("DSP patch already linked"); return 1; }
    if (!file_exists(AAP_DSP_IMG)) { alog("DSP image missing (reinstall)"); return 0; }
    pid = spawnl(P_NOWAIT, AAP_DSPLOAD, AAP_DSPLOAD, "on", AAP_DSP_IMG, (char*)0);
    if (pid <= 0) { alog("DSP patch: spawn failed"); return 0; }
    st = -1;
    for (int i = 0; i < 80; ++i) {               /* <= 20 s */
        if (waitpid(pid, &st, WNOHANG) == pid) break;
        struct timespec t = {0, 250000000}; nanosleep(&t, 0);
    }
    alog_val("DSP patch status", st);
    return st == 0;
}
static volatile unsigned* g_ring = 0;
/* 1 when libcicaa has published SPS/PPS (cfg_len > 0) for the running session.
 * 1.0 also waited for a NEW frame after the display stop. Android Auto sends no frame
 * while the screen does not change, so after OPTION/MENU -> Connect the picture often
 * did not come back until the map moved. cicaalive asks for an IDR when it attaches
 * (want_idr), and libcicaa now answers that request at once (input_drain). */
static int live_video_ready() {
    if (!g_ring) {
        int fd = shm_open("/cicaa_live", 0 /* O_RDONLY */);
        if (fd < 0) return 0;
        void* m = mmap(0, 4096, 0x100 /* QNX PROT_READ */, 1 /* MAP_SHARED */, fd, 0);
        close(fd);
        if (m == (void*)-1) return 0;
        g_ring = (volatile unsigned*)m;
    }
    /* ring_hdr: magic[0] size[1] wpos[2] rpos[3] reader_pid[4] want_idr[5] cfg_gen[6] cfg_len[7] frames_in[8] */
    if (g_ring[0] != 0x4c495631u) return 0;
    return g_ring[7] > 0;
}
static void status_show(bmw::PluginApp* app, const char* aa) {
    char line[200], v[160];
    pthread_mutex_lock(g_auto_mtx); copy_str(v, g_auto_text, sizeof v); pthread_mutex_unlock(g_auto_mtx);
    unsigned n = put_str(line, 0, aa ? aa : "");
    if (v[0] && !str_eq(v, "Player started.")) { n = put_str(line, n, " | "); n = put_str(line, n, v); }
    line[n] = 0;
    ui(app, MODEL_STATUS, line);
}
static void btn_leave_check();
static void ret_check();
/* upstream-1218 (josemalm32 1.1.2 "background thread stopped before unload", CarPlay fork 9ca64cf):
   aa_poll_thread is detached and its code is in this .so: aap_destroy asks it to stop and waits for it,
   else HmiMain could run unloaded code. */
static volatile int g_poll_alive = 0, g_poll_quit = 0, g_tail_stop = 0;
static volatile long g_tail_ms = 0;                        /* "bg": AA ended then, the poll thread only clears the HUD now */
static void* aa_poll_thread(void*) {
    bmw::PluginApp* app = g_app;
    char st[96];
    int live_req = 0, start_tries = 0;
    long start_ms = 0;
    g_live_user = 1; keymap_load();
    alog("=== AA session ===");
    if (!dsp_patch_ensure()) { ui(app, MODEL_STATUS, "Could not load the patched DSP (reinstall)"); }
    if (g_hud_send && g_e61) hud_areas_read(&g_poll_quit);
    while (app && !g_poll_quit) {
        if (!g_hud_bg) sleep(1);
        else for (int i = 0; i < 4 && !g_poll_quit; ++i) { struct timespec t = {0, 250000000}; nanosleep(&t, 0); hud_bg_post(); }
        if (g_poll_quit) break;
        btn_leave_check();
        if (g_e61) ret_check();
        status_show(app, snap(g_aa_status(), st, sizeof st));
        if (g_aa_mic_allow) mic_allow_update();   /* v3.1: mic only with AA on screen (v4.6.2: + FACBMIC hold) */
        int proj = g_aa_proj ? g_aa_proj() : 1;
        if (g_live_user && proj && view_in_front()) view_left();
        int want = g_live_user && proj && !g_reverse;   /* v3: never start in reverse */
        if (g_start_direct) { g_start_direct = 0; if (!want) live_req = 1; }   /* left again before we saw it: stop below */
        if (want && !live_req && live_video_ready()) {
            live_req = 1; start_tries = 1; start_ms = mono_ms(); alog("AA video -> start display"); auto_request(1);
        } else if (want && live_req && !g_live_disp && !auto_busy_control() && start_tries < 3 &&
                   (unsigned long)(mono_ms() - start_ms) > 2500UL && live_video_ready()) {
            /* v3: the start request came while the previous stop was still running (it is
               dropped then) or the start failed: ask again (auto resume needs this; v2 only
               had the Connect button for it) */
            ++start_tries; start_ms = mono_ms(); alog_val("display start again, try", start_tries); auto_request(1);
        } else if (!want && live_req) {
            live_req = 0; alog(proj ? "user left AA -> stop display" : "AA exit -> stop display");
            auto_request(4);
        }
        if (!g_aa_busy()) break;
    }
    if (live_req && !g_poll_quit) { alog("AA ended -> stop display"); auto_request(4); }
    if (g_aa_mic_allow) g_aa_mic_allow(0);
    char rs[160]; snap(g_aa_result(), rs, sizeof rs);
    status_show(app, rs[0] ? rs : snap(g_aa_status(), st, sizeof st));
    int bg = g_hud_bg;                                     /* a Connect after g_poll_alive = 0 reads hud.txt again */
    if (bg) {           /* AA is over: go on until the HUD has accepted the clear (or 20 failures, 2 min, Connect, unload) */
        g_tail_ms = mono_ms(); g_aa_polling = 0;
        while (!g_poll_quit && !g_tail_stop && g_hud_left && !g_hud_off && (unsigned long)(mono_ms() - g_tail_ms) < 120000UL) { struct timespec t = {0, 250000000}; nanosleep(&t, 0); hud_bg_post(); }
    }
    g_poll_alive = 0;   /* review: before g_aa_polling, so a new Connect never sees it cleared late */
    if (!bg) g_aa_polling = 0;                             /* bg: done above, a new Connect may have set it by now */
    return 0;
}
static void location_activate(bmw::PluginApp* app);
static void keys_install();
static int aa_button_press(const char* name);
static void btn_leave_check();
static bool onConnect(void* obj, const bmw::Parcel&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    if (aa_button_press("Connect")) return true;
    status_line(app);
    location_activate(app);
    keys_install();
    if (g_e61) page_app_learn();
    if (g_aa_polling) {             /* AA running in background -> bring it back */
        g_live_user = 1; g_focus_left = 0; g_btn_lost_ms = 0; g_ret = RET_NONE; g_page_focus = -1; g_page_wait = 0;
        g_aa_app = -1; g_aa_app_seen = -1;   /* review: Connect is the user's act -> learn the application again */
        if (g_aa_proj && !g_aa_proj() && g_aa_project) g_aa_project();
        /* Start the display right here as well: if the poll thread's earlier request was
           dropped (worker still closing after a quick OPTION -> Connect), pressing Connect
           again now always brings AA back. auto_request() ignores it while busy. */
        if (!g_live_disp && live_video_ready()) { g_start_direct = 1; auto_request(1); }
        return true;
    }
    if (g_poll_alive) {             /* "bg" only: a clear is pending, it gets at least 3 s */
        int wait = (unsigned long)(mono_ms() - g_tail_ms) < 3000UL;
        if (!wait) g_tail_stop = 1;
        ui(app, MODEL_STATUS, wait ? "Clearing the HUD, wait a few seconds" : "Clearing the HUD, press Connect again"); return true;
    }
    if (auto_busy_control() || g_iba.owns_resources() || g_iba_layer || g_iba_source_changed) {
        ui(app, MODEL_STATUS, "Closing previous video, wait a few seconds");
        return true;
    }
    if (!g_aa_start) {
        if (!file_exists(AAP_LIB)) { ui(app, MODEL_STATUS, "libcicaa.so missing (install)"); return true; }
        void* h = dlopen(AAP_LIB, 2 /* RTLD_NOW */);
        if (!h) { ui(app, MODEL_STATUS, "Could not load libcicaa.so"); return true; }
        g_aa_start = (fn_int)dlsym(h, "cicaa_start");
        g_aa_busy = (fn_int)dlsym(h, "cicaa_busy");
        g_aa_status = (fn_str)dlsym(h, "cicaa_status");
        g_aa_result = (fn_str)dlsym(h, "cicaa_result");
        g_aa_input = (fn_input)dlsym(h, "cicaa_input");
        g_aa_proj = (fn_int)dlsym(h, "cicaa_projection");
        g_aa_project = (fn_void)dlsym(h, "cicaa_project");
        g_aa_setlayout = (fn_setlayout)dlsym(h, "cicaa_set_layout");
        g_aa_layout = (fn_int)dlsym(h, "cicaa_layout");
        g_aa_mic_route = (fn_int)dlsym(h, "cicaa_mic_route");
        g_aa_mic_routed = (fn_setint)dlsym(h, "cicaa_mic_routed");
        g_aa_mic_allow = (fn_setint)dlsym(h, "cicaa_mic_allow");
        g_aa_voice = (fn_int)dlsym(h, "cicaa_voice_active");   /* v4.6.2-mic, optional */
        g_aa_speech_want = (fn_int)dlsym(h, "cicaa_speech_want");      /* mic-up1218, optional */
        g_aa_voice_conn = (fn_setint)dlsym(h, "cicaa_voice_conn");     /* mic-up1218, optional */
        g_aa_voice_busy = (fn_int)dlsym(h, "cicaa_voice_busy");        /* mic-up1218 review B1, optional */
        g_aa_event = (fn_str)dlsym(h, "cicaa_event");
        g_aa_hud = (fn_hud)dlsym(h, "cicaa_hud");                     /* hud-send, optional */
        if (!(g_aa_start && g_aa_busy && g_aa_status && g_aa_result)) { g_aa_start = 0; ui(app, MODEL_STATUS, "libcicaa.so incompatible"); return true; }
    }
    if (g_logs) mkdir(AAP_LOGDIR, 0755);
    /* v2 E61 Fullscreen: ask the phone for an 8:3 UI (720x270) for this session */
    if (g_aa_setlayout) {
        int wide = g_e61 && screen_mode() == 1 && !file_exists(AAP_VIDEO_TXT);
        g_aa_setlayout(wide ? AAP_WIDE_MARGIN_H : 0, wide ? AAP_WIDE_DPI : 0);
        alog_val("layout wide (Fullscreen 720x270)", wide);
    }
    g_focus_left = 0; g_btn_lost_ms = 0; g_ret = RET_NONE; g_bounce_ms = 0; g_page_focus = -1; g_page_wait = 0; g_start_direct = 0;
    g_aa_app = -1; g_aa_app_seen = -1;
    g_hud_send = hud_send_cfg(); g_hud_ar_ok = 0; g_hud_off = 0; g_hud_tested = 0; g_hud_fail = 0; g_hud_why = -1; g_hud_good = g_hud_refused = 0; g_hud_ack_clear = g_hud_ack = 0;   /* ack: an unanswered clear is sent again; the display is off here */
    if (g_hud_bg && !hud_bg_pinned()) g_hud_bg = 0;
    int rc = g_aa_start();
    if (rc != 0) { ui(app, MODEL_STATUS, rc == 1 ? "Already running" : "Error starting AA"); return true; }
    g_aa_polling = 1; g_poll_alive = 1; g_tail_stop = 0;
    if (spawn(&aa_poll_thread) != 0) { g_aa_polling = 0; g_poll_alive = 0; ui(app, MODEL_STATUS, "Error creating thread"); return true; }
    ui(app, MODEL_STATUS, "Connect the phone via USB...");
    return true;
}
/* The one status line of the page: "Screen: Normal | BT Audio" (" | Logs ON" instead of
 * the audio mode while logging). Refreshed when the page opens (also via a programmed
 * favourite button), on Connect and after every button press. It also re-reads the
 * audio mode for the next display start. */
static void status_line(bmw::PluginApp* app) {
    static const char* const kMode[3] = {"Normal", "Fullscreen", "Stretched"};
    g_iba_keep_audio = file_exists(AAP_AAUDIO_ON);
    char b[96]; unsigned n = put_str(b, 0, "Screen: ");
    n = put_str(b, n, kMode[screen_mode()]);
    if (g_logs) n = put_str(b, n, " | Logs ON");
    else n = put_str(b, n, g_iba_keep_audio ? " | AA Audio" : " | BT Audio");
    b[n] = 0;
    ui(app, MODEL_SCREEN, b);
}
static bool onPageFocus(void* obj, const KeyMap&) { status_line(static_cast<bmw::PluginApp*>(obj)); return false; }
/* Disconnect: ask libcicaa to end the AA session properly (ByeByeRequest). The phone
 * closes AA, the poll thread sees the session end and stops the display. A later
 * Connect works without re-plugging the cable (libcicaa V59/V60). */
static bool onDisconnect(void*, const bmw::Parcel&) {
    if (aa_button_press("Disconnect")) return true;
    if (g_aa_busy && g_aa_busy() && g_aa_input) { g_aa_input(CICAA_IN_BYEBYE, 0, 0); alog("Disconnect pressed"); }
    return true;
}
/* Switch Audio: BT Audio <-> AA Audio (aaaudio.on). The media channel is only announced
 * at service discovery, so a running session is ended (like Disconnect); the next
 * Connect uses the new mode. */
static bool onSwitchAudio(void* obj, const bmw::Parcel& p) {
    if (aa_button_press("Switch Audio")) return true;
    if (file_exists(AAP_AAUDIO_ON)) unlink(AAP_AAUDIO_ON);
    else { int f = open(AAP_AAUDIO_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }
    status_line(static_cast<bmw::PluginApp*>(obj));
    return onDisconnect(obj, p);
}
static bool onZoom(void* obj, const bmw::Parcel&) {
    if (aa_button_press("Zoom Mode")) return true;
    screen_mode_next();
    status_line(static_cast<bmw::PluginApp*>(obj));
    return true;
}
static bool onLogs(void* obj, const bmw::Parcel&) {
    if (aa_button_press("Logging")) return true;
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    if (g_logs) { unlink(AAP_LOGS_ON); g_logs = 0; }
    else {
        mkdir(AAP_LOGDIR, 0755);
        int f = open(AAP_LOGS_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { close(f); g_logs = 1; alog_start(); alog("=== logs ON, AAPlugin " AAP_VERSION " ==="); }
    }
    status_line(app);
    return true;
}

/* ======================= CIC position -> phone ======================= */
/* AAPlugin.xml: <raDataRequestModel id="230" modelType="vehicle.location" />. The names
 * are the RHMI ones of this HmiMain (CLocationProvider; others: vehicle.speed,
 * vehicle.acceleration, vehicle.mileage_in_km, vehicle.tankrange, mmi.units, ...). The
 * value arrives as a wide string "lat,lon" in CIC units (2^32 = 360 degrees), about once
 * per second, also in an underground car park (dead reckoning), "0,0" right after a CIC
 * start. Like the Today/PIM apps: handler registered at create, the update activated
 * on Connect.
 * The PluginApp/Parcel/BasicString<ushort> functions are looked up with dlsym, exactly
 * as in the build tested in the car: if a firmware lacks one of them the plugin still
 * loads and only the position forwarding is off. */
enum { DATA_LOCATION = 230 };
typedef void (*AddDataUpdateHandler)(bmw::PluginApp*, unsigned, const Handler&);
typedef void (*ActivateDataUpdate)(bmw::PluginApp*, unsigned, bool);
typedef bool (*ReadWString)(const bmw::Parcel*, void*);
typedef void (*WStringFn)(void*);
typedef const unsigned short* (*WStringCStr)(const void*);
static struct { ActivateDataUpdate activate; ReadWString read; WStringFn ctor, dtor; WStringCStr c_str; int ok; } g_vd;
static unsigned g_gps_n = 0;
static long g_gps_log_ms = 0;
static int parse_int(const char** p, int* v) {
    const char* s = *p; int neg = 0, any = 0; unsigned u = 0;
    if (*s == '-') { neg = 1; ++s; }
    while (*s >= '0' && *s <= '9') { u = u * 10 + (unsigned)(*s++ - '0'); any = 1; }
    *v = neg ? -(int)u : (int)u; *p = s; return any;
}
static bool onLocation(void*, const bmw::Parcel& parcel) {
    unsigned ws[4] = {0, 0, 0, 0};          /* bmw::BasicString<unsigned short> (one pointer) */
    char text[64]; unsigned n = 0;
    ++g_gps_n;
    g_vd.ctor(ws);
    const unsigned short* w = g_vd.read(&parcel, ws) ? g_vd.c_str(ws) : 0;
    for (; w && w[n] && n + 1 < sizeof text; ++n) text[n] = (char)w[n];
    text[n] = 0;
    g_vd.dtor(ws);
    /* v2: once a minute and without the coordinates (v1: every second, with them) */
    if (g_logs && (g_gps_n == 1 || (unsigned long)(mono_ms() - g_gps_log_ms) >= 60000UL)) {
        char b[96]; unsigned k = put_str(b, 0, "GPS n="); k = put_int(b, k, (int)g_gps_n);
        k = put_str(b, k, w ? (text[0] && !(text[0] == '0' && text[1] == ',') ? " fix" : " no fix") : " (read failed)"); b[k] = 0;
        alog(b); g_gps_log_ms = mono_ms();
    }
    const char* p = text; int lat, lon;
    if (!w || !parse_int(&p, &lat) || *p++ != ',' || !parse_int(&p, &lon)) return true;
    if (!lat && !lon) return true;           /* no position yet (right after a CIC start) */
    if (g_aa_input && g_aa_busy && g_aa_busy()) g_aa_input(CICAA_IN_LOCATION, lat, lon);
    return true;
}
static void location_init(bmw::PluginApp* app) {
    void* self = dlopen(0, 2);
    AddDataUpdateHandler add = 0;
    if (self) {
        add = (AddDataUpdateHandler)dlsym(self, "_ZN3bmw9PluginApp20addDataUpdateHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE");
        g_vd.activate = (ActivateDataUpdate)dlsym(self, "_ZN3bmw9PluginApp18activateDataUpdateEjb");
        g_vd.read = (ReadWString)dlsym(self, "_ZNK3bmw6Parcel11readWStringERNS_11BasicStringItEE");
        g_vd.ctor = (WStringFn)dlsym(self, "_ZN3bmw11BasicStringItEC1Ev");
        g_vd.dtor = (WStringFn)dlsym(self, "_ZN3bmw11BasicStringItED1Ev");
        g_vd.c_str = (WStringCStr)dlsym(self, "_ZNK3bmw11BasicStringItE5c_strEv");
    }
    if (add && g_vd.activate && g_vd.read && g_vd.ctor && g_vd.dtor && g_vd.c_str) {
        Handler h; h.object = app; h.stub = &onLocation;
        add(app, DATA_LOCATION, h);
        g_vd.ok = 1;
    }
    alog_val("GPS data update", g_vd.ok);
}
static void location_activate(bmw::PluginApp* app) {
    if (g_vd.ok) g_vd.activate(app, DATA_LOCATION, true);
}

/* ======================= iDrive input without addHandlerWithMap (E61 4.6.11) ======================= */
/* 4.6.11's libAppFramework has no addHandlerWithMap: every HMI action/event reaches a
 * plugin as a bmw::Parcel (PluginApp::handleMessage, proven from the car's library):
 *   action  (msg 0x40000000): uint16 action id, then the action's parameters
 *           -> addHandler(id, Delegate<Parcel>), the Parcel is positioned after the id;
 *   event   (msg 0x40000002): uint16 component, uint16 event (1 = focus)
 *           -> addHandler(id, sub, Delegate<Parcel>); the PIM apps of this HmiMain read a
 *              bool from a focus Parcel (Today::onFocus -> Parcel::readBool).
 * HmiMain (CLocalCommAdapter::onCallAction) serialises the action parameters with
 * CParametersHelper in mode 0: only parameter keys 0, 1, 2, 3, 8, 20 are written, values
 * only (no keys), big-endian, no length prefix (Parcel::writeData). The AUX terminalUI
 * (CAbstractTerminalUI::onOverlayGaugeInput) fires its action with one parameter, key 20
 * = controller code & 0x7f, taken only for codes 2, 8..14 and 53 (same codes as the E9x
 * TerminalUI field 11: 8 push, 9-12 directions, 13/14 rotary, 2 back). There is no
 * down/up state and no detent count in it.
 * NOT proven: that this firmware sends the controller to a plugin's terminalUI at all
 * (only through an overlay gauge); whether one press gives one or two events. Hence:
 * every Parcel is logged in hex (Logging ON) and decoded defensively; an empty Parcel
 * (CHANNEL_AVAILABLE on show/hide of the AUX page carries a parameter key 21, which mode 0
 * drops) is only logged. */
typedef unsigned (*ParcelAvail)(const bmw::Parcel*);
typedef int (*ParcelReadData)(const bmw::Parcel*, unsigned char*, unsigned);
static ParcelAvail g_pc_avail = 0;
static ParcelReadData g_pc_read = 0;
static int g_pc_tried = 0;
/* v2: E61 4.6.11 never opens the terminalUI page (the E61 XML has none: on this firmware
 * it is the AUX page, which rebuilds its own video route and, per the user's car test,
 * is where MENU used to land after AA). */
static int tui_allowed() {
    return !g_iba_profile || !(g_iba_profile->flags & IBA_F_AUX_TUI);
}
/* Reads up to cap bytes that are left in the Parcel (consumes them). -1 = Parcel API missing. */
static int parcel_bytes(const bmw::Parcel& p, unsigned char* buf, unsigned cap) {
    if (!g_pc_tried) {
        g_pc_tried = 1;
        void* self = dlopen(0, 2);
        if (self) {
            g_pc_avail = (ParcelAvail)dlsym(self, "_ZNK3bmw6Parcel9dataAvailEv");
            g_pc_read = (ParcelReadData)dlsym(self, "_ZNK3bmw6Parcel8readDataEPhj");
        }
        alog_val("Parcel API", g_pc_avail && g_pc_read);
    }
    if (!g_pc_avail || !g_pc_read) return -1;
    unsigned n = g_pc_avail(&p);
    if (n > 0x10000U) return -1;              /* nonsense size: do not read */
    if (n > cap) n = cap;
    if (n && !(g_pc_read(&p, buf, n) & 0xff)) return -1;
    return (int)n;
}
static void parcel_log(const char* tag, unsigned id, const unsigned char* b, int n) {
    if (!g_logs) return;
    static const char hx[] = "0123456789abcdef";
    char t[160]; unsigned k = put_str(t, 0, tag); k = put_str(t, k, " id="); k = put_int(t, k, (int)id);
    k = put_str(t, k, " n="); k = put_int(t, k, n);
    if (n > 0) { t[k++] = ' '; for (int i = 0; i < n && i < 32; ++i) { t[k++] = hx[b[i] >> 4]; t[k++] = hx[b[i] & 15]; } }
    t[k] = 0; alog(t);
}
/* bool of a focus Parcel: 1 / 0, -1 = unknown (no data). Byte width not known -> any
 * non-zero byte counts as true. */
static int parcel_bool(const unsigned char* b, int n) {
    if (n <= 0) return -1;
    for (int i = 0; i < n; ++i) if (b[i]) return 1;
    return 0;
}
static unsigned g_tk_last = 0;
static long g_tk_last_ms = 0;
static void tui_key(unsigned code) {
    unsigned key = code & 0x7f;
    if (g_focus_left && !g_live_user && g_aa_polling) { g_live_user = 1; g_focus_left = 0; alog("key -> resume AA display"); return; }
    if (!g_live_disp || !g_aa_input) return;
    long now = mono_ms();
    if (key == 13) { g_aa_input(CICAA_IN_REL, 65536, 1); return; }    /* rotary clockwise, one detent */
    if (key == 14) { g_aa_input(CICAA_IN_REL, 65536, -1); return; }   /* counter-clockwise */
    if (key >= 64 || !g_keymap[key]) return;
    /* no down/up in the Parcel: one event = one click. A second event of the same key within
       250 ms is taken for the release of the same press (not proven which of both happens). */
    if (key == g_tk_last && (unsigned long)(now - g_tk_last_ms) < 250UL) { g_tk_last_ms = now; return; }
    g_tk_last = key; g_tk_last_ms = now;
    g_aa_input(CICAA_IN_KEY, g_keymap[key], 1);
    g_aa_input(CICAA_IN_KEY, g_keymap[key], 0);
}
static bool onKeysParcel(void*, const bmw::Parcel& p) {
    unsigned char b[32]; int n = parcel_bytes(p, b, sizeof b);
    parcel_log("TUI action", AA_KEYS, b, n);
    if (n >= 4) {                 /* parameter 20 = controller code, uint32 big-endian */
        unsigned v = ((unsigned)b[0] << 24) | ((unsigned)b[1] << 16) | ((unsigned)b[2] << 8) | b[3];
        alog_val("KEY", (int)v);
        tui_key(v);
    }
    return true;
}
/* v1 registered ONE handler for (10, 1) and (11, 1) and logged both as "focus page id=10".
 * 11 is the first button (Connect), so a rotary turn on the page (focus Connect -> next
 * button) looked like "page focus lost" and stopped the AA display. v1 car log: the
 * "00" and the next "ff" came 1-4 s apart, each followed by a Connect press - too fast
 * for MENU -> menu -> Android Auto, i.e. most likely the knob. v2: own handler per id. */
/* v3 (E61): why did the plugin page lose the focus while AA was shown? Evidence = the
 * last ZBE event (CCS hooks) and the reverse gear (CReverseGear hook):
 *   BOUNCE   BACK, push, a direction or the knob within 1.5 s: the key went to AA and the
 *            HMI also acted on its (invisible) page -> open the page again at once, the
 *            picture stays (no stop/start); if the page is not back in 2.5 s -> leave.
 *   USER     MENU or another CIC button within 1.5 s: the user wants the CIC -> leave
 *            (Connect brings AA back, as v2).
 *   REVERSE  reverse engaged now or changed < 3 s ago: PDC -> leave, come back 5 s after
 *            reverse is off (the reverse hook itself also stops the display at once).
 *   POPUP    nothing of the above (climate overlay, phone, traffic info...) -> leave, come
 *            back 4 s later unless the CIC was used meanwhile.
 * Without the CCS push hook every loss is USER (v2 behaviour). */
enum { LR_BOUNCE, LR_USER, LR_REVERSE, LR_POPUP };
static int leave_reason(long now) {
    if (g_reverse || (g_reverse_ms && (unsigned long)(now - g_reverse_ms) < 3000UL)) return LR_REVERSE;
    if (!g_zbe_push_ok) return LR_USER;
    long kp = g_zbe_press_ms, kr = g_zbe_rot_ms;
    int recent_key = kp && (unsigned long)(now - kp) < 1500UL;
    if (recent_key) {
        int k = g_zbe_press_key;
        return (k == 2 || (k >= 8 && k <= 12)) ? LR_BOUNCE : LR_USER;
    }
    if (kr && (unsigned long)(now - kr) < 1500UL) return LR_BOUNCE;
    return LR_POPUP;
}
static void trigger_main(const char* why) {
    if (!g_app) return;
    alog(why);
    UiGuard g; g_app->triggerEvent(EVENT_MAIN);   /* hmiAction 3 -> plugin page 10 */
}
static void page_back() {
    if (g_bounce_ms) { g_bounce_ms = 0; alog("page back after bounce (AA stayed on screen)"); return; }
    g_page_wait = 0;
    if (g_live_user) return;
    if (g_ret != RET_NONE && g_aa_polling) {
        if (g_reverse || (g_reverse_ms && (unsigned long)(mono_ms() - g_reverse_ms) < 5000UL)) { g_page_wait = 1; return; }
        g_ret = RET_NONE; g_live_user = 1; g_focus_left = 0; g_btn_lost_ms = 0;
        alog("page back -> resume AA display");
    }
}
/* AA never covers the PDC / camera view or another application, also while it starts and when the page gets no focus loss.
 * Idea: josemalm32/bmw-cic-androidauto, camera guard and pull request #162 ("AA started while the PDC view was in front": the
 * page is opened again after the view; a key during the view keeps AA away); own code. Applications 11..13 = PDC / camera / side
 * view are from there; on this car only 11 was seen, in front of AA, meaning not confirmed. */
static void page_app_learn() { int a = active_app(); if (a == g_page_app) return; alog_val("Connect pressed in application", a); if (a >= 0 && (a < 11 || a > 13)) g_page_app = a; }
static int view_in_front() {
    if (!g_e61) return 0;
    if (g_reverse) return 1;
    int a = active_app();
    return (a >= 11 && a <= 13) || (a >= 0 && g_page_app >= 0 && a != g_page_app && !g_bounce_ms);   /* bounce: our page is on its way back */
}
static void view_left() {                                  /* as a focus loss: ret_check() brings AA back once the page's application is in front again */
    if (!g_live_user) return;
    long now = mono_ms();
    g_ret = leave_reason(now) == LR_USER ? RET_NONE : RET_TIMED; g_ret_loss_ms = now; g_ret_tries = 0; g_ret_next_ms = now;
    g_ret_app = g_page_app >= 0 ? g_page_app : g_aa_app; g_ret_same = 0; g_ret_app_log = -2;
    if (g_ret == RET_TIMED) {                              /* review J1: no endless "away, back" loop */
        int n = 0; for (int i = 0; i < 3; ++i) if (g_view_ret_ms[i] && (unsigned long)(now - g_view_ret_ms[i]) < 60000UL) ++n;
        if (n >= 3) { g_ret = RET_PAGE; alog("view: 3 auto returns in 60 s -> no more (AA resumes when its page opens)"); }
        else { g_view_ret_ms[2] = g_view_ret_ms[1]; g_view_ret_ms[1] = g_view_ret_ms[0]; g_view_ret_ms[0] = now ? now : 1; }
    }
    g_live_user = 0; g_focus_left = 1; g_btn_lost_ms = 0; g_bounce_ms = 0;
    zbe_release();
    alog_val("PDC / another application in front -> no AA picture, application", active_app());
}
/* HMI thread, every tick of the display: 1 = away now. One tick of grace for a mere change of the application. */
static int view_guard() {
    static int n = 0;
    if (!view_in_front()) { n = 0; return 0; }
    int a = active_app();
    if (!g_reverse && (a < 11 || a > 13) && ++n < 2) return 0;
    view_left(); return 1;
}
static void page_focus(const bmw::Parcel& p) {
    unsigned char b[32]; int n = parcel_bytes(p, b, sizeof b);
    int focused = parcel_bool(b, n);
    parcel_log("focus page", PAGE_MAIN, b, n);
    if (focused >= 0) g_page_focus = focused;
    if (g_tui_opened) return;
    if (focused == 1) { if (g_e61) page_back(); return; }
    /* Without our terminalUI page the plugin page stays the HMI page while AA is shown:
       its focus loss (MENU, BACK, PDC, a popup...) leaves the AA display. */
    if (focused != 0 || !g_live_user) return;
    long now = mono_ms();
    /* car log 22.12: a popup took the focus back 5 ms after the auto return, before the display was on; that loss was dropped
       and AA stayed over the popup. Not timed: no second auto return over it, the page gets the focus when the popup closes. */
    if (g_e61 && g_aa_polling && (!g_live_disp || (unsigned long)(now - g_live_disp_ms) <= 2000UL) && (!g_aa_proj || g_aa_proj())) {
        g_live_user = 0; g_focus_left = 1; g_btn_lost_ms = 0; g_bounce_ms = 0;
        g_ret = g_live_disp && leave_reason(now) == LR_USER ? RET_NONE : RET_PAGE;   /* MENU right after display on: as later */
        zbe_release();
        alog("page focus lost while AA starts -> no AA until the page is back"); return;
    }
    if (!g_live_disp) return;
    if (!g_e61 || (unsigned long)(now - g_live_disp_ms) <= 2000UL) { leave_aa("page focus lost -> leave AA display"); return; }
    int r = leave_reason(now);
    /* review: a ZBE key just before a PDC/camera view (PDC button) must not bounce the page over it */
    if (r == LR_BOUNCE) { int a = active_app(); if (a >= 0 && g_aa_app >= 0 && a != g_aa_app) r = LR_POPUP; }
    if (r == LR_BOUNCE) {
        int recent = 0;
        for (int i = 0; i < 3; ++i) if (g_bounce_hist[i] && (unsigned long)(now - g_bounce_hist[i]) < 15000UL) ++recent;
        if (recent >= 3) r = LR_USER;                   /* no loops: 3 bounces in 15 s -> leave */
        else {
            g_bounce_hist[2] = g_bounce_hist[1]; g_bounce_hist[1] = g_bounce_hist[0]; g_bounce_hist[0] = now;
            alog_val("page focus lost after ZBE key -> bounce back, key", g_zbe_press_key);
            g_bounce_ms = now ? now : 1;
            trigger_main("bounce -> open the plugin page (event 206)");
            return;
        }
    }
    g_ret_loss_ms = now; g_ret_tries = 0; g_ret_next_ms = now;
    g_ret_app = g_aa_app; g_ret_same = 0; g_ret_app_log = -2;
    if (r == LR_USER) { g_ret = RET_NONE; alog_val("page focus lost after CIC key -> leave AA display, key", g_zbe_press_key); }
    else { g_ret = RET_TIMED; alog(r == LR_REVERSE ? "page focus lost, reverse gear -> leave AA display, auto return armed"
                                                   : "page focus lost, popup/overlay -> leave AA display, auto return armed"); }
    g_live_user = 0; g_focus_left = 1; g_btn_lost_ms = 0;
    zbe_release();
}
/* A key for the CIC (not one of AA's: BACK, push, directions) while AA covers a page without the focus: no focus loss will
 * follow, so the key itself is the way out (car log 22.12: NAV, MENU, OPTION, RADIO, CD did nothing for 40 s). */
static void key_leave(int key) {
    if (!g_e61 || g_page_focus != 0 || !g_live_disp || !g_live_user || key < 0 || key == 2 || (key >= 8 && key <= 12)) return;
    g_ret = RET_NONE; g_live_user = 0; g_focus_left = 1; g_btn_lost_ms = 0; g_bounce_ms = 0;
    zbe_release();
    alog_val("CIC key, page without focus -> leave AA display, key", key);
}
/* poll thread, once a second (E61) */
static void ret_check() {
    long now = mono_ms();
    if (g_zbe_held && (unsigned long)(now - g_zbe_held_ms) > 3000UL) { zbe_release(); alog("ZBE key held > 3 s -> released on the phone"); }
    if (g_bounce_ms && (unsigned long)(now - g_bounce_ms) > 2500UL) {
        g_bounce_ms = 0;
        if (g_live_disp && g_live_user) { leave_aa("bounce: plugin page did not come back -> leave AA display"); g_ret = RET_PAGE; }
    }
    /* review: learn once (AA on screen > 2 s, two equal polls); another application in front while the
       picture is still up (PDC/camera without a focus loss) = leave AA with auto return, never re-learn */
    if (g_live_disp && g_live_user && !g_focus_left && (unsigned long)(now - g_live_disp_ms) > 2000UL) {
        int a = active_app();
        if (a >= 0 && a == g_aa_app_seen) {
            if (g_aa_app < 0 && !view_in_front()) { g_aa_app = a; alog_val("AA runs in application", a); }
            else if (g_aa_app >= 0 && a != g_aa_app) {
                alog_val("another application in front of AA", a);
                leave_aa("  -> leave AA display, auto return armed");
                g_ret = RET_TIMED; g_ret_loss_ms = now; g_ret_tries = 0; g_ret_next_ms = now;
                g_ret_app = g_aa_app; g_ret_same = 0; g_ret_app_log = -2;
            }
        }
        g_aa_app_seen = a;
    } else g_aa_app_seen = -1;
    if (g_page_wait) {                                     /* the page has the focus already: no event will come */
        int a = active_app();
        if (g_page_focus != 1) g_page_wait = 0;
        else if (a < 0 || g_aa_app < 0 || a == g_aa_app) page_back();
        if (g_page_wait) return;
    }
    if (g_ret != RET_TIMED) return;
    if (!g_aa_polling || g_live_user) { g_ret = RET_NONE; return; }
    long loss = g_ret_loss_ms, kp = g_zbe_press_ms, kr = g_zbe_rot_ms;
    if ((kp && kp - loss > 0) || (kr && kr - loss > 0)) {
        g_ret = RET_PAGE; alog("CIC used after the popup -> no auto return (AA resumes when its page opens)"); return;
    }
    if (g_reverse) return;
    /* PLAN 07.12 rule 1: only back to AA while the phone still projects */
    if (g_aa_proj && !g_aa_proj()) { g_ret = RET_NONE; alog("auto return: phone left AA -> cancelled"); return; }
    /* rule 2: never over the PDC/camera (or any other) screen: wait until the application AA ran in is in
       front again for 2 polls (the view closed by itself); unknown -> no auto return at all */
    int app = active_app();
    if (app < 0 || g_ret_app < 0) {
        g_ret = RET_PAGE; alog("auto return: active application unknown -> off (AA resumes when its page opens)"); return;
    }
    if (app != g_ret_app_log) { g_ret_app_log = app; alog_val("auto return: active application now", app); }
    if (app != g_ret_app) { g_ret_same = 0; return; }
    if (++g_ret_same < 2) return;
    long due = loss + 4000;
    if (g_reverse_ms && g_reverse_ms + 5000 - due > 0) due = g_reverse_ms + 5000;
    if (now - due < 0 || now - g_ret_next_ms < 0) return;
    if (g_ret_tries >= 3) { g_ret = RET_PAGE; alog("auto return: plugin page did not open, given up"); return; }
    ++g_ret_tries; g_ret_next_ms = now + 3000;
    trigger_main("auto return -> open the plugin page (event 206)");
    if (g_page_focus != 0) page_back();                    /* the page never lost the focus: no event will come */
}
/* Page buttons in their order on the page (AAPlugin.xml): rotating the iDrive on the page
 * moves the HMI focus between them. */
static const unsigned kBtnIds[5] = {11, 15, 12, 16, 14};
static void btn_focus(int idx, const bmw::Parcel& p) {
    unsigned char b[32]; int n = parcel_bytes(p, b, sizeof b);
    int focused = parcel_bool(b, n);
    parcel_log("focus button", kBtnIds[idx], b, n);
    if (focused == 1) {
        int prev = g_btn_last;
        g_btn_cur = idx; g_btn_last = idx; g_btn_lost_ms = 0;
        /* fallback rotary when the controller hooks are not installed: one button = one
           detent (stops at the ends of the 5-button list) */
        if (aa_input_mode() && !g_zbe_rot_ok && !g_idrive_off && prev >= 0 && prev != idx && g_aa_input) {
            int d = idx - prev; if (g_idrive_inv) d = -d;
            g_aa_input(CICAA_IN_REL, 65536, d);
            alog_val("button focus -> rotary", d);
        }
    } else if (focused == 0 && g_btn_cur == idx) {
        g_btn_cur = -1; long t = mono_ms(); g_btn_lost_ms = t ? t : 1;
    }
}
/* poll thread (1 s): a button lost the focus and none of ours got it within 0.7 s -> the
   HMI left the page (MENU, BACK, a popup, PDC...) -> back to the car display */
static void btn_leave_check() {
    long lost = g_btn_lost_ms;
    if (!g_e61 || !lost || g_btn_cur >= 0 || (unsigned long)(mono_ms() - lost) < 700UL) return;
    g_btn_lost_ms = 0;
    if (g_live_disp) leave_aa("page buttons lost the focus -> leave AA display");
}
static void focus_parcel(int, const bmw::Parcel& p) {   /* AA page 210 (E9x only) */
    unsigned char b[32]; int n = parcel_bytes(p, b, sizeof b);
    int focused = parcel_bool(b, n);
    parcel_log("focus AA", AA_SCREEN, b, n);
    if (g_live_disp) {
        if (focused == 1) return;
        if ((unsigned long)(mono_ms() - g_live_disp_ms) > 2000UL) { g_live_user = 0; g_focus_left = 1; alog("focus lost -> leave AA display"); }
        return;
    }
    if (focused != 0 && g_focus_left && g_aa_polling) { g_focus_left = 0; g_live_user = 1; alog("focus back -> resume AA display"); }
}
static bool onFocusParcel(void*, const bmw::Parcel& p) { focus_parcel(0, p); return false; }
static bool onPageFocusParcel(void* obj, const bmw::Parcel& p) {
    if (!g_live_disp) status_line(static_cast<bmw::PluginApp*>(obj));
    page_focus(p);
    return false;
}
#define AAP_BTN_FOCUS(i) static bool onBtnFocus##i(void* obj, const bmw::Parcel& p) { \
    if (!g_live_disp && kBtnIds[i] == 11) { status_line(static_cast<bmw::PluginApp*>(obj)); } \
    btn_focus(i, p); return false; }
AAP_BTN_FOCUS(0) AAP_BTN_FOCUS(1) AAP_BTN_FOCUS(2) AAP_BTN_FOCUS(3) AAP_BTN_FOCUS(4)
#undef AAP_BTN_FOCUS
/* A page button pressed while AA is shown (the page is invisible under the picture): it
 * is the iDrive push meant for AA, never Disconnect/Logging/... by accident. With the
 * controller hook the push already went to the phone. Returns 1 = consumed. */
static int aa_button_press(const char* name) {
    if (!aa_input_mode()) return 0;
    if (!g_zbe_push_ok && !g_idrive_off && g_aa_input) { g_aa_input(CICAA_IN_KEY, 23, 1); g_aa_input(CICAA_IN_KEY, 23, 0); }
    if (g_logs) { char b[96]; unsigned k = put_str(b, 0, "button "); k = put_str(b, k, name); k = put_str(b, k, " while AA shown -> AA select"); b[k] = 0; alog(b); }
    return 1;
}
static void add_sub(bmw::PluginApp* app, unsigned id, unsigned sub, bool (*stub)(void*, const bmw::Parcel&)) {
    Handler h; h.object = app; h.stub = stub; app->addHandler(id, sub, h);
}
/* E9x: addHandlerWithMap(id, Delegate<Map>) / (id, sub, Delegate<Map>) */
typedef void (*AddMap1)(bmw::PluginApp*, unsigned, const KeyHandler&);
typedef void (*AddMap2)(bmw::PluginApp*, unsigned, unsigned, const KeyHandler&);
static int input_install(bmw::PluginApp* app) {
    void* self = dlopen(0, 2);
    AddMap1 m1 = self ? (AddMap1)dlsym(self, "_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE") : 0;
    AddMap2 m2 = self ? (AddMap2)dlsym(self, "_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE") : 0;
    if (m1 && m2) {               /* E9x firmware: as in 1.1.0 */
        KeyHandler keys = {app, &onKeys}, focus = {app, &onFocus}, page = {app, &onPageFocus};
        m1(app, AA_KEYS, keys);
        m2(app, AA_SCREEN, 1, focus);
        m2(app, PAGE_MAIN, 1, page);         /* page opened -> fresh status line */
        m2(app, PAGE_MAIN_FIRST, 1, page);
        return 1;
    }
    add(app, AA_KEYS, &onKeysParcel);
    add_sub(app, AA_SCREEN, 1, &onFocusParcel);
    add_sub(app, PAGE_MAIN, 1, &onPageFocusParcel);
    add_sub(app, kBtnIds[0], 1, &onBtnFocus0);   /* 11 = PAGE_MAIN_FIRST */
    add_sub(app, kBtnIds[1], 1, &onBtnFocus1);
    add_sub(app, kBtnIds[2], 1, &onBtnFocus2);
    add_sub(app, kBtnIds[3], 1, &onBtnFocus3);
    add_sub(app, kBtnIds[4], 1, &onBtnFocus4);
    return 2;
}

/* ---- v3: iDrive (ZBE) + reverse gear, E61 4.6.11 only, addresses pinned ----
 * v2 hooked CPxyControlElementsEC::CErgoCmd1*: installed (=1), but the v2 car log has not
 * one ERGO line in a whole drive with knob turns and presses. EC is the rear-seat "Ergo
 * Commander": its proxy only has factory instances CHAMP2 / RSE_HIGH_LEFT / RSE_HIGH_RIGHT.
 * The front iDrive of the CIC is the Central Control System (CPxyCentralControlSystem,
 * instance ZGW_02 = via the gateway), consumed by CMainMenuCCSController. Proven statically
 * from the car's HmiMain (B1003-500-0947B), tools/openplugin/check_zbe.py checks every row:
 *   CccsRotaryEncoder  slot-6 handler 0x0891992c, getters (this, out*):
 *     0x0891983c u16 this+134  absolute detent counter; onCCSRotaryEncoder keeps the last
 *                              value (state+34) and steps by new - last
 *     0x0891988c int this+140  scluster (onCCSRotaryEncoder expects 30)
 *   CccsPushButton     slot-6 handler 0x08919ccc, getters:
 *     0x08919b8c int this+136  key state: 0 released, 1 pressed, 2/3 long (switch in
 *                              onCCSPushButton, 0x081d72a6)
 *     0x08919bdc int this+140  deflexion direction, bits 1/2/4/8, 0 = released
 *     0x08919c2c int this+144  scluster: 30 = knob (sensor 1 = push), 29 = deflexion,
 *                              0 = the buttons around the knob, 1/2 = right/left buttons
 *     0x08919c7c int this+148  sensor (cluster 0: one bit per button)
 *   onCCSPushButton turns them into the HMI controller codes, the same numbers the E9x
 *   TerminalUI delivered (car-verified there: 8 push, 9-12 directions, 2 back):
 *     cluster 30 + sensor 1 -> 8; deflexion 1 -> 9, 2 -> 12, 4 -> 10, 8 -> 11;
 *     cluster 0: sensor 1,2,4,8,16,32,64 -> 1,2,3,5,4,7,6 (tables at 0x081d6a80 / 0x081d6c48).
 *   GUESSED: 1 = MENU (it alone gets an extra press handling), 9/10/11/12 = up/down/
 *   left/right (E9x comment "9 north, 10 south, 11 west, 12 east"), rotary sign.
 *   CPxyVehicle::CReverseGear  handler 0x08a2fa48, getter 0x08a2f9f8 int this+124;
 *     CPDCController::onReverseGear: value 2 = reverse engaged.
 * Every hook calls the CIC handler first (the HMI gets everything unchanged), then reads
 * the parsed values with the class getter. Installed at the first Connect only if the
 * vtable entry and the first 12 bytes of every getter match, restored in aap_destroy. */
typedef int (*ZHandler)(void*, void*);
typedef int (*ZGetI)(void*, int*);
typedef int (*ZGetS)(void*, short*);
enum { ZH_ROT, ZH_PUSH, ZH_REV, ZH_N };
struct ZHook { const char* vtable; const char* tag; unsigned long expect, orig; unsigned long* slot; ZHandler hook; };
static int zbe_rot(void*, void*);
static int zbe_push(void*, void*);
static int zbe_rev(void*, void*);
static ZHook g_zh[ZH_N] = {
    {"_ZTVN24CPxyCentralControlSystem17CccsRotaryEncoderE", "ZBE rotary hook", 0x0891992cUL, 0, 0, &zbe_rot},
    {"_ZTVN24CPxyCentralControlSystem14CccsPushButtonE", "ZBE push hook", 0x08919cccUL, 0, 0, &zbe_push},
    {"_ZTVN11CPxyVehicle12CReverseGearE", "reverse gear hook", 0x08a2fa48UL, 0, 0, &zbe_rev},
};
/* getter, field offset, field size (checked against HmiMain by check_zbe.py) */
struct ZGet { unsigned long addr; int off, size; };
enum { ZG_RPOS, ZG_RCL, ZG_PST, ZG_PDIR, ZG_PCL, ZG_PSEN, ZG_GEAR, ZG_N };
static const ZGet kZGet[ZG_N] = {
    {0x0891983cUL, 134, 2}, {0x0891988cUL, 140, 4},
    {0x08919b8cUL, 136, 4}, {0x08919bdcUL, 140, 4}, {0x08919c2cUL, 144, 4}, {0x08919c7cUL, 148, 4},
    {0x08a2f9f8UL, 124, 4},
};
static const unsigned long kKeyGetterSig[3] = {0x2f962f86UL, 0x2fe62fc6UL, 0xc70e4f22UL};
static unsigned g_zget_ok = 0;                 /* bit per kZGet row */
static int g_rot_last = -1;
static int g_pb_last[4] = {-9, -9, -9, -9};    /* last push message (cluster, sensor, dir, state) */
static int zget(int i, void* self, int* v) {
    if (!(g_zget_ok & (1u << i))) return 0;
    if (kZGet[i].size == 2) { short s = 0; int ok = ((ZGetS)kZGet[i].addr)(self, &s) & 0xff; *v = (unsigned short)s; return ok; }
    return ((ZGetI)kZGet[i].addr)(self, v) & 0xff;
}
static void zbe_release() {      /* any thread: let go of a key still held on the phone */
    int k = g_zbe_held;
    if (k && g_aa_input) g_aa_input(CICAA_IN_KEY, k, 0);
    g_zbe_held = 0;
}
/* HMI controller code of a push message (as onCCSPushButton), -1 = none */
static int zbe_code(int cl, int sen, int dir) {
    if (cl == 30) return sen == 1 ? 8 : -1;
    if (cl == 29) return dir == 1 ? 9 : dir == 2 ? 12 : dir == 4 ? 10 : dir == 8 ? 11 : -1;
    if (cl == 0) {
        static const int s[7] = {1, 2, 4, 8, 16, 32, 64}, k[7] = {1, 2, 3, 5, 4, 7, 6};
        for (int i = 0; i < 7; ++i) if (sen == s[i]) return k[i];
        return -1;
    }
    if (cl == 1) return sen == 1 ? 49 : sen == 2 ? 51 : -1;
    if (cl == 2) return sen == 1 ? 48 : sen == 2 ? 50 : -1;
    return -1;
}
static void zlog(const char* tag, const int* v, int n) {
    if (!g_logs) return;
    char t[128]; unsigned k = put_str(t, 0, tag);
    for (int i = 0; i < n; ++i) { t[k++] = ' '; k = put_int(t, k, v[i]); }
    if (aa_input_mode()) k = put_str(t, k, " (AA)");
    t[k] = 0; alog(t);
}
/* ---- v4.2: while AA is shown the CIC HMI does not see the iDrive at all (except MENU) ----
 * User (v4 test): rotation went to AA, but the tilts / BACK were ALSO executed by the CIC
 * (tilt left = back -> out of AA). Both CCS handlers have exactly the shape of the PTT
 * handler that v3.1 already consumes in the car (proven, disassembly of HmiMain
 * 0x0891992c / 0x08919ccc, code pinned below): for a status message (msg+8 == 12)
 *   valid(this,0) 0x08a6ce38; decode every field of the message into this+124...;
 *   valid(this,1); notify(this+80, this) + notify(this+112, this) 0x088dd29c; return 1.
 *   rotary: +124 (31) +128 (31) 0x0891a2c4, +132 0x08a7111c(0,0xff), +134 0x08a712c0(0,0xffff),
 *           +136 = 3 if msg[5]==1 else 0x0891a34c(3), +140 0x0891a390(63), +144 0x0891a3d4(3)
 *   push:   +124/+128 0x0891a2c4(31), +132 0x08a7111c(0,0xff), +136 0x0891a418(15),
 *           +140 0x0891a45c(15), +144 0x0891a390(63), +148 0x0891a4a0(0xff)
 * The hook does the same WITHOUT the two notify calls (no listener = no CIC reaction), so
 * the plugin's getters still read the new values. MENU (HMI code 1, idrive.txt pass=...)
 * goes to the CIC handler as before; once a key was given to the CIC, every message until
 * it is released goes there too (no stuck key). Not consumed: anything but a status
 * message, AA not on screen, idrive.txt "off"/"share". Installed only if the handler code
 * (incl. literal pool) is byte-identical to the pinned copy.
 * GUESS: that the CIC rotary controller does not jump on the first turn after AA (it
 * steps by "new counter - last counter it saw"); that code 1 is MENU (car log: key=1 ->
 * the CIC left AA as for MENU). */
static const unsigned long kZbeRotCode[92] = {
    0x2f962f86UL, 0x2fe62fc6UL, 0xc7494f22UL, 0x3c0cdc48UL, 0x69436ef3UL, 0x8f062558UL,
    0xe5046853UL, 0x0103d145UL, 0xa077e600UL, 0x61530009UL, 0x61107108UL, 0x880c601cUL,
    0x880f8d04UL, 0xe50b8966UL, 0x0009a069UL, 0x0103d13eUL, 0x6483e500UL, 0x757c6593UL,
    0x0103d13cUL, 0x2008e61fUL, 0xe0008d60UL, 0x91646483UL, 0x351c6593UL, 0x0103d138UL,
    0x2008e61fUL, 0xe0008d56UL, 0x915b6483UL, 0x351c6593UL, 0xd1349759UL, 0xe6000103UL,
    0x8d4b2008UL, 0x6483e000UL, 0x65939152UL, 0xd730351cUL, 0x0103d130UL, 0x2008e600UL,
    0xe0008d40UL, 0x71056183UL, 0x88016010UL, 0x64838f05UL, 0x727c6293UL, 0xa00ae103UL,
    0x913e1213UL, 0x351c6593UL, 0x0103d127UL, 0x2008e603UL, 0xe0008d2cUL, 0x91356483UL,
    0x351c6593UL, 0x0103d123UL, 0x2008e63fUL, 0xe0008d22UL, 0x912c6483UL, 0x351c6593UL,
    0x0103d11fUL, 0x2008e603UL, 0xe0008d18UL, 0xd11d6493UL, 0xe5010103UL, 0x74506493UL,
    0x0103d11bUL, 0x64936593UL, 0xd11a7470UL, 0x65930103UL, 0xe001a008UL, 0x0103d118UL,
    0xa0030009UL, 0xd1170009UL, 0xe6000103UL, 0x4f266fe3UL, 0x6cf66ef6UL, 0x000b69f6UL,
    0x008068f6UL, 0x00ff0084UL, 0x00880086UL, 0x0090008cUL, 0x00441590UL, 0x00152a4eUL,
    0x001534caUL, 0x0000094aUL, 0x00000936UL, 0x00157778UL, 0x0000ffffUL, 0x00157906UL,
    0x0000096aUL, 0x0000099aUL, 0x000009caUL, 0x00153420UL, 0xfffc387aUL, 0xfffc3870UL,
    0x00153cb2UL, 0x0015295cUL
};
static const unsigned long kZbePushCode[86] = {
    0x2f962f86UL, 0x2fe62fc6UL, 0xc7444f22UL, 0x3c0cdc43UL, 0x69436ef3UL, 0x8f062558UL,
    0xe5046853UL, 0x0103d140UL, 0xa06ce600UL, 0x61530009UL, 0x61107108UL, 0x880c601cUL,
    0x880f8d04UL, 0xe50b895bUL, 0x0009a05eUL, 0x0103d139UL, 0x6483e500UL, 0x757c6593UL,
    0x0103d137UL, 0x2008e61fUL, 0xe0008d55UL, 0x91596483UL, 0x351c6593UL, 0x0103d133UL,
    0x2008e61fUL, 0xe0008d4bUL, 0x91506483UL, 0x351c6593UL, 0xd12f974eUL, 0xe6000103UL,
    0x8d402008UL, 0x6483e000UL, 0x65939147UL, 0xd12b351cUL, 0xe60f0103UL, 0x8d362008UL,
    0x6483e000UL, 0x6593913eUL, 0xd127351cUL, 0xe60f0103UL, 0x8d2c2008UL, 0x6483e000UL,
    0x65939135UL, 0xd123351cUL, 0xe63f0103UL, 0x8d222008UL, 0x912de000UL, 0x351c6593UL,
    0xd11f9626UL, 0x64830103UL, 0x8d182008UL, 0x6493e000UL, 0x0103d11cUL, 0x6493e501UL,
    0xd11b7450UL, 0x65930103UL, 0x74706493UL, 0x0103d119UL, 0xa0086593UL, 0xd118e001UL,
    0x00090103UL, 0x0009a003UL, 0x0103d116UL, 0x6fe3e600UL, 0x6ef64f26UL, 0x69f66cf6UL,
    0x68f6000bUL, 0x00840080UL, 0x008800ffUL, 0x0090008cUL, 0x00090094UL, 0x00441204UL,
    0x001526aeUL, 0x0015312aUL, 0x000005aaUL, 0x00000596UL, 0x001573d8UL, 0x000006c0UL,
    0x000006f0UL, 0x00000610UL, 0x0000070cUL, 0x00153096UL, 0xfffc34f0UL, 0xfffc34e6UL,
    0x00153928UL, 0x001525d2UL
};
static int g_zbe_consume_ok = 0;        /* handler code matched */
static int g_zbe_cic_hold = 0;          /* a key press was given to the CIC: pass until released */
static unsigned long g_zbe_consumed = 0;
typedef int (*ZValid)(void*, int);
typedef int (*ZDec3)(void*, void*, int);
typedef int (*ZDec4)(void*, void*, int, int);
static int zbe_consuming() { return g_zbe_consume_ok && !g_idrive_share && !g_idrive_off && aa_input_mode(); }
static int zbe_status(void* msg) { return msg && ((const unsigned char*)msg)[8] == 12; }
static int zbe_rot_decode(void* self, void* msg) {     /* = handler 0x0891992c without notify */
    char* t = (char*)self;
    ((ZValid)0x08a6ce38UL)(self, 0);
    if (!((ZDec3)0x0891a2c4UL)(msg, t + 124, 31) || !((ZDec3)0x0891a2c4UL)(msg, t + 128, 31) ||
        !((ZDec4)0x08a7111cUL)(msg, t + 132, 0, 0xff) || !((ZDec4)0x08a712c0UL)(msg, t + 134, 0, 0xffff)) return 0;
    if (((const unsigned char*)msg)[5] == 1) *(int*)(t + 136) = 3;
    else if (!((ZDec3)0x0891a34cUL)(msg, t + 136, 3)) return 0;
    if (!((ZDec3)0x0891a390UL)(msg, t + 140, 63) || !((ZDec3)0x0891a3d4UL)(msg, t + 144, 3)) return 0;
    ((ZValid)0x08a6ce38UL)(self, 1);
    return 1;
}
static int zbe_push_decode(void* self, void* msg) {    /* = handler 0x08919ccc without notify */
    char* t = (char*)self;
    ((ZValid)0x08a6ce38UL)(self, 0);
    if (!((ZDec3)0x0891a2c4UL)(msg, t + 124, 31) || !((ZDec3)0x0891a2c4UL)(msg, t + 128, 31) ||
        !((ZDec4)0x08a7111cUL)(msg, t + 132, 0, 0xff) || !((ZDec3)0x0891a418UL)(msg, t + 136, 15) ||
        !((ZDec3)0x0891a45cUL)(msg, t + 140, 15) || !((ZDec3)0x0891a390UL)(msg, t + 144, 63) ||
        !((ZDec3)0x0891a4a0UL)(msg, t + 148, 0xff)) return 0;
    ((ZValid)0x08a6ce38UL)(self, 1);
    return 1;
}
static void zbe_push_notify(void* self) {              /* = end of handler 0x08919ccc (0x08919da2..0x08919db4) */
    char* t = (char*)self;
    ((void (*)(void*, void*))0x088dd29cUL)(t + 80, self);
    ((void (*)(void*, void*))0x088dd29cUL)(t + 112, self);
}
static int zbe_rot(void* self, void* msg) {
    int rc;
    if (zbe_consuming() && zbe_status(msg)) { rc = zbe_rot_decode(self, msg); g_zbe_consumed++; }
    else rc = ((ZHandler)g_zh[ZH_ROT].orig)(self, msg);     /* CIC, unchanged */
    int pos = 0, cl = -1;
    if (!zget(ZG_RPOS, self, &pos)) return rc;
    zget(ZG_RCL, self, &cl);
    int prev = g_rot_last; g_rot_last = pos;
    if (prev < 0 || pos == prev) return rc;
    int d = (short)(pos - prev);
    g_zbe_rot_ms = mono_ms();
    if (g_live_disp) { int v[3] = {pos, d, cl}; zlog("ZBE rot pos/step/cl", v, 3); }   /* cheap: only while AA shown */
    if (d < -32 || d > 32 || g_idrive_off || !g_aa_input || !aa_input_mode()) return rc;
    g_aa_input(CICAA_IN_REL, 65536, g_idrive_inv ? -d : d);
    return rc;
}
static int zbe_push(void* self, void* msg) {
    int rc, consumed = 0;
    int cl = -1, sen = -1, dir = -1, st = -1;
    if (!g_zbe_cic_hold && zbe_consuming() && zbe_status(msg)) {
        rc = zbe_push_decode(self, msg);
        if (rc && zget(ZG_PCL, self, &cl) && zget(ZG_PST, self, &st)) {
            zget(ZG_PSEN, self, &sen); zget(ZG_PDIR, self, &dir);
            int k = zbe_code(cl, sen, dir), dn = cl == 29 ? dir != 0 : st != 0;
            if (k >= 0 && k < 32 && (g_idrive_pass & (1ul << k))) {   /* release too: it can come twice (review F1) */
                /* the message is a stream already read by zbe_push_decode: the CIC handler would decode an
                   empty one (car log 22.12: MENU ignored), so do only the rest of it, its two notify calls */
                zbe_push_notify(self);
                g_zbe_cic_hold = dn;
                if (dn) alog_val("ZBE key given to the CIC (pass), key", k);
            } else { consumed = 1; g_zbe_consumed++; }
        } else rc = ((ZHandler)g_zh[ZH_PUSH].orig)(self, msg);
    } else rc = ((ZHandler)g_zh[ZH_PUSH].orig)(self, msg);
    if (!zget(ZG_PCL, self, &cl) || !zget(ZG_PST, self, &st)) return rc;
    zget(ZG_PSEN, self, &sen); zget(ZG_PDIR, self, &dir);
    if (g_zbe_cic_hold && !consumed && st == 0 && dir == 0) g_zbe_cic_hold = 0;   /* released at the CIC */
    int cur[4] = {cl, sen, dir, st};
    if (cur[0] == g_pb_last[0] && cur[1] == g_pb_last[1] && cur[2] == g_pb_last[2] && cur[3] == g_pb_last[3]) return rc;
    for (int i = 0; i < 4; ++i) g_pb_last[i] = cur[i];
    int key = zbe_code(cl, sen, dir);
    int down = cl == 29 ? dir != 0 : st != 0;
    { int v[6] = {key, st, cl, sen, dir, consumed}; zlog("ZBE key/state/cl/sensor/dir/consumed", v, 6); }
    long now = mono_ms();
    if (down && key >= 0) { g_zbe_press_key = key; g_zbe_press_ms = now ? now : 1; }
    if (!down) { zbe_release(); return rc; }
    if (!consumed) key_leave(key);
    /* to the phone while AA is shown: push, the four directions, BACK (keymap.txt can change
       the Android codes; MENU and the other buttons stay with the CIC) */
    if (key != 8 && key != 2 && !(key >= 9 && key <= 12) && !(consumed && key >= 0 && key < 64 && g_keymap[key])) return rc;
    if (g_idrive_off || !g_aa_input || !aa_input_mode()) return rc;
    int code = g_keymap[key];
    if (!code || code == g_zbe_held) return rc;
    zbe_release();
    g_aa_input(CICAA_IN_KEY, code, 1);
    g_zbe_held = code; g_zbe_held_ms = now;
    return rc;
}
static int zbe_rev(void* self, void* msg) {
    int rc = ((ZHandler)g_zh[ZH_REV].orig)(self, msg);
    int g = -1;
    if (!zget(ZG_GEAR, self, &g)) return rc;
    int r = g == 2;
    if (r == g_reverse) return rc;
    long t = mono_ms(); g_reverse = r; g_reverse_ms = t ? t : 1; alog_val("reverse gear", g);
    /* Safety: never keep AA on the screen in reverse (PDC / camera first), whatever the HMI
       focus does: stop the display now; ret_check() brings it back 5 s after reverse is off. */
    if (r && g_aa_polling && g_live_user) {
        /* PLAN 07.12 rule 1: auto return only if the AA picture really was on screen (not when the phone
           had left AA, or the display was still starting: then Connect brings it back) */
        int shown = g_live_disp;
        g_ret = shown ? RET_TIMED : RET_NONE; g_ret_loss_ms = t; g_ret_tries = 0; g_ret_next_ms = t;
        g_ret_app = g_aa_app; g_ret_same = 0; g_ret_app_log = -2;
        g_live_user = 0; g_focus_left = 1; g_btn_lost_ms = 0; g_bounce_ms = 0;
        zbe_release();
        alog(shown ? "reverse gear -> leave AA display, auto return armed" : "reverse gear, AA not on screen -> no auto return");
    }
    return rc;
}
static void idrive_cfg() {
    char b[64]; int f = open(AAP_IDRIVE_TXT, 0), n = 0;
    g_idrive_off = g_idrive_inv = g_idrive_share = 0; g_idrive_pass = 1ul << 1;
    if (f < 0) return;
    n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return;
    b[n] = 0;
    for (int i = 0; i < n; ++i) {
        if ((b[i] == 'o' || b[i] == 'O') && (b[i + 1] == 'f' || b[i + 1] == 'F')) g_idrive_off = 1;
        if ((b[i] == 'i' || b[i] == 'I') && (b[i + 1] == 'n' || b[i + 1] == 'N')) g_idrive_inv = 1;
        if ((b[i] == 's' || b[i] == 'S') && (b[i + 1] == 'h' || b[i + 1] == 'H')) g_idrive_share = 1;
        if ((b[i] == 'p' || b[i] == 'P') && (b[i + 1] == 'a' || b[i + 1] == 'A') && i + 4 < n && b[i + 4] == '=') {
            /* pass=1,3 : HMI key codes that still go to the CIC while AA is shown (default 1 = MENU) */
            unsigned long m = 0; int v = -1;
            for (int j = i + 5; j <= n; ++j) {
                char c = j < n ? b[j] : 0;
                if (c >= '0' && c <= '9') v = (v < 0 ? 0 : v * 10) + (c - '0');
                else { if (v >= 0 && v < 32) m |= 1ul << v; v = -1; if (c != ',') break; }
            }
            g_idrive_pass = m | (1ul << 1);            /* MENU always passes: the way out of AA */
        }
    }
}
static void zbe_install(void* self) {
    idrive_cfg();
    alog_val("idrive.txt off", g_idrive_off); alog_val("idrive.txt invert", g_idrive_inv);
    alog_val("idrive.txt share", g_idrive_share); alog_val("idrive pass mask", (int)g_idrive_pass);
    if (!g_e61 || !self) return;                       /* addresses are the E61 4.6.11 ones */
    for (int i = 0; i < ZG_N; ++i) {
        const unsigned long* g = (const unsigned long*)kZGet[i].addr;
        if (g[0] == kKeyGetterSig[0] && g[1] == kKeyGetterSig[1] && g[2] == kKeyGetterSig[2]) g_zget_ok |= 1u << i;
    }
    alog_val("ZBE getters ok mask (127 = all)", (int)g_zget_ok);
    {   /* v4.2: consume only if both handlers are exactly the analysed code */
        const unsigned long* r = (const unsigned long*)0x0891992cUL; const unsigned long* q = (const unsigned long*)0x08919cccUL;
        int ok = (g_zget_ok & ((1u << ZG_PST) | (1u << ZG_PCL) | (1u << ZG_PSEN) | (1u << ZG_PDIR))) == ((1u << ZG_PST) | (1u << ZG_PCL) | (1u << ZG_PSEN) | (1u << ZG_PDIR));
        for (int i = 0; ok && i < 92; ++i) ok = r[i] == kZbeRotCode[i];
        for (int i = 0; ok && i < 86; ++i) ok = q[i] == kZbePushCode[i];
        g_zbe_consume_ok = ok;
        alog_val("ZBE consume (CIC does not see iDrive while AA is shown)", ok);
    }
    static const unsigned need[ZH_N] = {(1u << ZG_RPOS), (1u << ZG_PST) | (1u << ZG_PCL), (1u << ZG_GEAR)};
    for (int k = 0; k < ZH_N; ++k) {
        ZHook& h = g_zh[k];
        unsigned long* vt = (unsigned long*)dlsym(self, h.vtable);
        unsigned long* slot = vt ? vt + 8 : 0;          /* vtable symbol + 32 bytes = slot 6 */
        int ok = slot && *slot == h.expect && (g_zget_ok & need[k]) == need[k];
        if (ok) { h.orig = *slot; h.slot = slot; *slot = (unsigned long)h.hook; }   /* one aligned store */
        if (ok && k == ZH_ROT) g_zbe_rot_ok = 1;
        if (ok && k == ZH_PUSH) g_zbe_push_ok = 1;
        if (ok && k == ZH_REV) g_rev_ok = 1;
        alog_val(h.tag, ok ? 1 : slot ? (int)*slot : 0);
    }
}
static void zbe_restore() {
    for (int k = 0; k < ZH_N; ++k) if (g_zh[k].slot) { *g_zh[k].slot = g_zh[k].orig; g_zh[k].slot = 0; }
    g_zbe_rot_ok = g_zbe_push_ok = g_rev_ok = 0;
}

/* ======================= steering-wheel / panel skip keys -> phone ======================= */
/* In AA Audio mode the music comes from the phone over USB, but the CIC sends the skip
 * keys to its own active entertainment source: they never reach the plugin (TerminalUI
 * only gets the controller). HmiMain exports the proxy classes by name, so the plugin
 * replaces one entry of their vtables (in HmiMain's writable data, no code is patched):
 *   CPxyControlElementsMFL::CSearchSwitch1   steering-wheel search keys
 *   CPxyCECenterStack::CPushButtonSkip       |<< >>| under the CD/DVD slot
 * vtable[8] is the message handler (this, msg). The hook calls the original first (the
 * CIC behaves exactly as before), then reads the key state with the class getter
 * (this, int*): 1 / 2 = pressed, 0 = released, every state arrives twice.
 * Steering wheel: 1 = next, 2 = previous. Panel: 1 = previous, 2 = next.
 * Only in AA Audio mode and while a session runs, the state goes to the phone as media
 * key 87 NEXT / 88 PREVIOUS (down, then up on release); duplicates are dropped. In BT
 * Audio mode nothing is sent: the CIC's Bluetooth source gets the keys as always.
 * Safety: installed at the first Connect (not at create, so a mistake cannot cause a
 * boot loop), only if the vtable entry and the first 12 bytes of the getter match the
 * running HmiMain (addresses written for 9283417A, translated by iba_a() for the other
 * known builds); restored in aap_destroy. */
typedef int (*MsgHandler)(void*, void*);
typedef void (*KeyGetter)(void*, int*);
struct KeyHook {
    const char* vtable; unsigned long orig, getter; MsgHandler hook;
    unsigned long* slot; const char* tag;
};
static int key_hook_mfl(void*, void*);
static int key_hook_panel(void*, void*);
static KeyHook g_kh[2] = {
    {"_ZTVN22CPxyControlElementsMFL14CSearchSwitch1E", 0x08ba0bb0UL, 0x08ba0b60UL, &key_hook_mfl, 0, "KEY mfl"},
    {"_ZTVN17CPxyCECenterStack15CPushButtonSkipE", 0x08b935dcUL, 0x08b9358cUL, &key_hook_panel, 0, "KEY panel"},
};
static int g_keys_tried = 0, g_key_held = 0;
static void key_forward(int v) {
    if (!g_iba_keep_audio || !g_aa_input || !g_aa_busy || !g_aa_busy()) return;
    int code = v == 1 ? 87 : v == 2 ? 88 : 0;             /* KEYCODE_MEDIA_NEXT / _PREVIOUS */
    if (!code) {                                           /* released */
        if (v == 0 && g_key_held) { g_aa_input(CICAA_IN_KEY, g_key_held, 0); g_key_held = 0; }
        return;
    }
    if (code == g_key_held) return;                        /* repeated state */
    if (g_key_held) g_aa_input(CICAA_IN_KEY, g_key_held, 0);
    g_aa_input(CICAA_IN_KEY, code, 1);
    g_key_held = code;
}
static int key_hook(int which, void* self, void* msg) {
    int rc = ((MsgHandler)g_kh[which].orig)(self, msg);   /* CIC first, unchanged */
    int v = -1;
    ((KeyGetter)g_kh[which].getter)(self, &v);
    alog_val(g_kh[which].tag, v);
    if (which == 1 && (v == 1 || v == 2)) v = 3 - v;      /* panel: 1 = previous, 2 = next */
    key_forward(v);
    return rc;
}
static int key_hook_mfl(void* self, void* msg) { return key_hook(0, self, msg); }
static int key_hook_panel(void* self, void* msg) { return key_hook(1, self, msg); }
static void ptt_install(void* self);
static void keys_install() {
    if (g_keys_tried) return;
    g_keys_tried = 1;
    iba_profile_select();                                  /* iba_a() needs the build profile */
    g_e61 = g_iba_profile && (g_iba_profile->flags & IBA_F_AUX_TUI);
    alog_val("E61 mode", g_e61);
    void* self = dlopen(0, 2);
    for (int k = 0; k < 2; ++k) {
        KeyHook& h = g_kh[k];
        unsigned long* vt = self ? (unsigned long*)dlsym(self, h.vtable) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;             /* vtable symbol + 32 bytes */
        h.orig = iba_a(h.orig); h.getter = iba_a(h.getter);  /* this HmiMain build */
        const unsigned long* g = (const unsigned long*)h.getter;
        int ok = slot && *slot == h.orig && g[0] == kKeyGetterSig[0] && g[1] == kKeyGetterSig[1] && g[2] == kKeyGetterSig[2];
        if (ok) { h.slot = slot; *slot = (unsigned long)h.hook; }   /* one aligned store */
        alog_val(k ? "keys panel hook" : "keys mfl hook", ok ? 1 : slot ? (int)*slot : 0);
    }
    zbe_install(self);
    ptt_install(self);
}
static void ptt_restore();
static void keys_restore() {
    for (int k = 0; k < 2; ++k) if (g_kh[k].slot) { *g_kh[k].slot = g_kh[k].orig; g_kh[k].slot = 0; }
    zbe_restore();
    ptt_restore();
}

/* ======================= v3.1: car microphone + AA voice (E61 4.6.11 only) =======================
 * OPT-IN: everything below only runs when mic.txt starts with "on" (keys_install, first
 * Connect). Without it no hook is installed, no request is made: exactly v3.
 *
 * 1. Voice key (PTT) on the steering wheel -> Android Auto assistant.
 *    Proven from this HmiMain (tools/openplugin/check_mic.py checks every value):
 *    CPxyControlElementsMFL::CPTTButton1 (vtable symbol + 32 = slot 6) = handler 0x08924118,
 *    the listener that starts the CIC's voice control is CSpeechActivationFilter::onMFLButton1
 *    ("MFL PTT pressed"), it reads the key with the getter 0x089240c8 (int this+124).
 *    The handler, for a status message (msg+8 == 12): valid(this,0) 0x08a6ce38,
 *    decode(msg, this+124, 3) 0x08924714, valid(this,1), then notifies the listeners
 *    (0x088dd29c on this+80 and this+112), return 1. Upstream (E9x C16A, car-tested): the
 *    same handler shape; every press reaches 3 proxy instances.
 *    Hook: while the AA picture is on screen (and a session runs) a status message is
 *    decoded exactly like the CIC does, but the listeners are NOT notified (the CIC voice
 *    control does not start); on the first change 0 -> pressed KEYCODE_SEARCH (84) down+up
 *    goes to the phone (opens the assistant). Otherwise the CIC handler runs unchanged.
 *    Installed only if the vtable slot, the 212 code bytes of the handler (incl. its call
 *    literals) and the getter prologue are exactly those of this HmiMain; restored at destroy.
 * 2. Speech audio connection 0x31 while libcicaa asks for it (cicaa_mic_route): the phone
 *    has the microphone open, or its answer is still playing (~4 s tail). Proven: this
 *    HmiMain's CSpeechActivationFilter::onISpeechDialogStatus builds connection 0x31 (and
 *    0x2C) with the same function and proxy member the plugin uses for C4 (0x0892074c on
 *    CPxyConnectionMaster+0x6c0). Upstream (C16A, car): 0x31 routes the car microphone to
 *    FACBMIC and makes FABSDS audible; it displaces C4 (music pauses) and C4 does not come
 *    back by itself -> after releasing 0x31 the plugin asks for C4 again when the AA Audio
 *    mode holds it (BT Audio mode released C4 long ago: nothing to restore). HMI thread
 *    only (auto_tick), own handles; the display stop waits until C4 is back before it
 *    releases C4 (iba_do). Never requested while the AA picture is not shown. */
/* v4.6.2-mic: mic.txt is read here in full (95 bytes; v3.1 only checked "on"):
 *   route=own   (default) the plugin builds 0x31 itself, now already at the PTT press
 *   route=cic   PTT in AA also runs the CIC's own handler: the BMW voice activation
 *               (CSpeechActivationFilter) builds 0x31 the way the CIC accepts it; libcicaa
 *               keeps FACBMIC open while AA is shown (hold) so scp cannot take the mic
 *   route=auto  own; after the first refused 0x31 (car logs v3.1/v4.2: always ack=0) the
 *               following presses of this HmiMain run use cic
 *   route=none / noroute   no speech connection at all (diagnostics, as v3.1 "noroute")
 *   hold        FACBMIC kept open while the AA picture is shown (also implied by cic/auto)
 *   stop=back|search|home|off   2nd PTT press while the AA voice session is active
 *               (default back = KEYCODE_BACK 4; search = KEYCODE_SEARCH 84 again)
 * Only the first word decides "on"; everything else unknown is ignored. */
enum { MRT_NONE = 0, MRT_OWN = 1, MRT_CIC = 2, MRT_AUTO = 3, MRT_UP = 4 };
static int g_mic_rt = MRT_OWN, g_mic_hold = 0, g_mic_stopkey = 4;
static int g_mic_rid = 0x31;                /* v4.6.3: own speech connection id: rid=2c tries 0x2C (also built by the BMW dialog); v4.6.4: route=most / rid=2e = 0x2E (MIC -> SDS) */
static int g_mic_early = 0;                 /* v4.6.3: "early" = own 0x31 already at the PTT press (v4.6.2 default) */
static int g_mic_nofab = 0;                 /* mic-up1218: route=up-nofab / nofab: never 0x58 (no FABNavi) */
static volatile int g_mic_cic = 0;             /* cic path active now (route=cic, or auto after a refusal) */
static volatile long g_ptt_ms = 0;             /* last PTT press that went to AA */
static volatile int g_ptt_stopped = 0;         /* rc1: last AA press was a STOP */
static int tok(const char* b, const char* t) {  /* t found in b at a word start (after ' ', ',', tab) */
    for (int i = 0; b[i]; ++i) {
        if (i && b[i - 1] != ' ' && b[i - 1] != ',' && b[i - 1] != '\t' && b[i - 1] != '\n' && b[i - 1] != '\r') continue;
        int k = 0; while (t[k] && b[i + k] == t[k]) ++k;
        if (!t[k]) return 1;
    }
    return 0;
}
static int mic_cfg_on() {
    char b[98]; int f = open(AAP_MIC_TXT, 0), n;   /* rc2 review: +2, c1/c2 below may read b[n+1], b[n+2] */
    for (unsigned k = 0; k < sizeof b; ++k) b[k] = 0;
    if (f < 0) return 0;
    n = read(f, b, 95); close(f);
    if (n <= 0) return 0;
    b[n] = 0; int i = 0;
    for (int k = 0; k < n; ++k) if (b[k] >= 'A' && b[k] <= 'Z') b[k] = (char)(b[k] - 'A' + 'a');
    while (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n') ++i;
    char c0 = b[i], c1 = b[i + 1], c2 = b[i + 2];
    int on = c0 == 'o' && c1 == 'n' && (c2 == 0 || c2 == ' ' || c2 == '\t' || c2 == '\r' || c2 == '\n' || c2 == ',');
    if (!on) return 0;
    const char* p = b + i;
    g_mic_rt = tok(p, "route=none") || tok(p, "noroute") ? MRT_NONE : tok(p, "route=cic") ? MRT_CIC :
               tok(p, "route=auto") ? MRT_AUTO : tok(p, "route=up") ? MRT_UP : MRT_OWN;
    g_mic_hold = tok(p, "hold") || g_mic_rt == MRT_CIC || g_mic_rt == MRT_AUTO || g_mic_rt == MRT_UP;
    g_mic_stopkey = tok(p, "stop=off") ? 0 : tok(p, "stop=search") ? 84 : tok(p, "stop=home") ? 3 : 4;
    g_mic_nofab = g_mic_rt == MRT_UP && (tok(p, "route=up-nofab") || tok(p, "nofab"));
    g_mic_up = g_mic_rt == MRT_UP;
    g_mic_early = tok(p, "early");
    g_mic_rid = tok(p, "rid=2c") ? 0x2c : 0x31;
    /* v4.6.4: ConnectionMaster connID table (CicHighEceUsaSecond 0x097ad020, tools/openplugin/check_mic.py):
       0x31 = eSRC_SDS (0xCE/02/01) -> eSNK_SPEAKERS (amp 0x22/01/03): the speech PROMPT output, not the mic;
       0x2E = eSRC_MIC (MicrophoneInput 0x26/00/01, the ULF with MIC_OVER_MOST) -> eSNK_SDS (0xCE/02/01):
              the car microphone into the CIC's own speech input; 0x2C = eSRC_MIC -> eSNK_SDS_BASIS (0x11/02/01).
       route=most = own route with 0x2E; rid=2e/rid=31 override (rid=2c kept). */
    if (tok(p, "route=most")) g_mic_rid = 0x2e;
    if (tok(p, "rid=2e")) g_mic_rid = 0x2e;
    if (tok(p, "rid=31")) g_mic_rid = 0x31;
    g_mic_cic = g_mic_rt == MRT_CIC;
    if (g_logs) {
        char m[120]; unsigned k = put_str(m, 0, "MIC plugin cfg: route=");
        k = put_str(m, k, g_mic_rt == MRT_NONE ? "none" : g_mic_rt == MRT_CIC ? "cic" : g_mic_rt == MRT_AUTO ? "auto" :
                          g_mic_rt == MRT_UP ? (g_mic_nofab ? "up-nofab" : "up") : "own");
        k = put_str(m, k, " hold="); k = put_int(m, k, g_mic_hold);
        k = put_str(m, k, " stopkey="); k = put_int(m, k, g_mic_stopkey);
        k = put_str(m, k, " early="); k = put_int(m, k, g_mic_early);
        k = put_str(m, k, " rid="); k = put_int(m, k, g_mic_rid);
        if (g_mic_rt == MRT_UP) { k = put_str(m, k, " up: mic 46 (0x2E) voice "); k = put_int(m, k, g_mic_nofab ? 0 : 0x58); }
        m[k] = 0; alog(m);
    }
    return 1;
}
/* HMI poll (1 s): bit 0 = AA picture on screen (mic allowed), bit 1 = keep FACBMIC open now.
 * An older libcicaa takes any non-zero value as "allowed" (same as before). */
static void mic_allow_update() {
    static int last = -1;
    int allow = g_mic_on && aa_input_mode();
    int v = allow ? 1 | (g_mic_hold ? 2 : 0) : 0;
    g_aa_mic_allow(v);
    if (v != last) { alog_val("MIC allow (1 = AA on screen, 3 = + FACBMIC hold)", v); last = v; }
}
/* ---- speech route 0x31 (HMI thread) ---- */
enum { MR_IDLE, MR_REQ, MR_HELD, MR_REL, MR_RELDONE, MR_C4 };
static struct { int st; unsigned h; long t, retry; int block, c4; } g_mr = {MR_IDLE, 0, 0, 0, 0, 0};
/* v4.6.3: block = own 0x31 refused -> no new request until the phone's mic cycle is over (v4.6.2
   asked again 10 s later, each time ~0.2 s after the phone had resumed music on C4);
   c4 = connect C4 again (AA Audio). 0xC4 is outside the CIC source management: when a speech
   request (ours, refused or not, or the BMW dialog's on the cic path) displaced it, nobody gives it
   back -> car log 20261130e: phone plays, DSP decodes real AAC, no sound until the display restart
   requested C4 again. */
static volatile int g_ptt_cic_voice = 0;       /* cic path: a START press went to the CIC too */
static const char* const kMrNames[] = {"idle", "requested", "held", "releasing", "released", "C4 again"};
/* mic-up1218 route=up: connection in flight/held (0x2E mic, 0x58 voice), target, refusals in this
   episode (upstream: 3 tries 1 s apart), FABNavi gate open (libcicaa cicaa_voice_conn) */
static struct { int conn, want, tries, gate, rel; long retry, closed, rel_at; } g_up = {0, 0, 0, 0, 0, 0, 0, 0};   /* rel: release tries (review J2) */
static void up_gate(int on) {
    if (g_up.gate == on) return;
    g_up.gate = on;
    if (!on) g_up.closed = mono_ms();
    if (g_aa_voice_conn) g_aa_voice_conn(on);
    alog_val(on ? "MIC up: 0x58 granted -> FABNavi gate OPEN" : "MIC up: FABNavi gate CLOSED (before any 0x58 release), was", on ? g_up.conn : 1);
}
static void mr_set(int st) {
    if (g_mr.st == st) return;
    g_mr.st = st; g_mr.t = mono_ms();
    if (g_logs) {
        char b[64]; unsigned n = put_str(b, 0, "MIC route 0x");
        int id = g_mic_rt == MRT_UP && st != MR_C4 ? g_up.conn : g_mic_rid;
        b[n++] = "0123456789abcdef"[(id >> 4) & 15]; b[n++] = "0123456789abcdef"[id & 15];
        n = put_str(b, n, " -> "); n = put_str(b, n, kMrNames[st]); b[n] = 0; alog(b);
    }
    if (g_mic_rt == MRT_UP) {
        if (g_aa_mic_routed) g_aa_mic_routed(st == MR_HELD && g_up.conn == 0x2e);
        if (st == MR_HELD && g_up.conn == 0x58) up_gate(1);
        return;
    }
    if (g_aa_mic_routed && !g_mic_cic) g_aa_mic_routed(st == MR_HELD);
}
static void mic_err_log(const char* what, unsigned h, int err) {
    if (!g_logs) return;
    char b[120]; unsigned n = put_str(b, 0, what); n = put_str(b, n, " handle=0x");
    for (int s = 12; s >= 0; s -= 4) b[n++] = "0123456789abcdef"[(h >> s) & 15];
    n = put_str(b, n, " err="); n = put_int(b, n, err);
    n = put_str(b, n, " ms_after_ptt="); n = put_int(b, n, g_ptt_ms ? (int)(mono_ms() - g_ptt_ms) : -1); b[n] = 0; alog(b);
}
/* review J2, route=up: a release not sent (rc 0) or refused leaves the connection ours: it stays "held" (gate and routing
   untouched, they are already off) and is sent again 1 s later, 3 tries in all, each logged */
static int mr_issue(int build, unsigned short id);
static void up_rel_failed(const char* why) {
    g_mr.st = MR_HELD; g_mr.t = mono_ms(); g_up.rel_at = g_mr.t + 1000;
    alog_val(why, g_up.rel);
    if (g_up.rel >= 3) alog_val("MIC up: release given up after 3 tries, still held, conn", g_up.conn);
}
static void up_release(long now) {
    if (g_up.rel >= 3 || (g_up.rel && now - g_up.rel_at < 0)) return;
    ++g_up.rel; alog_val("MIC up: release try", g_up.rel);
    if (mr_issue(0, (unsigned short)g_up.conn)) mr_set(MR_REL); else up_rel_failed("MIC up: release NOT SENT, try");
}
static int mic_route_ack(int build, unsigned h, int ok, int err) {
    if (g_mr.st == MR_IDLE || h != g_mr.h) return 0;
    if (g_mr.st == MR_REQ && build && g_mic_rt == MRT_UP) {
        alog_val(g_up.conn == 0x58 ? "MIC up: 0x58 (voice) build ack" : "MIC up: 0x2E (mic) build ack", ok);
        if (ok) { g_up.tries = 0; mr_set(MR_HELD); return 1; }
        mic_err_log(g_up.conn == 0x58 ? "MIC up: 0x58 REFUSED by the CIC:" : "MIC up: 0x2E REFUSED by the CIC:", h, err);
        g_up.tries++; g_up.retry = mono_ms() + 1000; g_mr.c4 = 1;   /* a refused request may still displace C4 (v4.6.3) */
        alog_val(g_up.tries >= 3 ? "MIC up: given up for this episode after tries" : "MIC up: retry in 1 s, tries", g_up.tries);
        mr_set(MR_IDLE);
        return 1;
    }
    if (g_mr.st == MR_REQ && build) {
        alog_val("MIC route 0x31 build ack", ok);
        if (!ok) mic_err_log("MIC route 0x31 REFUSED by the CIC:", h, err);
        if (ok) mr_set(MR_HELD);
        else {
            g_mr.retry = mono_ms() + 10000; g_mr.block = 1; g_mr.c4 = 1; mr_set(MR_IDLE);
            if (g_mic_rt == MRT_AUTO && !g_mic_cic) {
                g_mic_cic = 1;
                alog("MIC route=auto: own 0x31 refused -> next PTT presses also start the CIC voice activation (cic path)");
            }
        }
        return 1;
    }
    if (g_mr.st == MR_REL && !build && !ok && g_mic_rt == MRT_UP) { mic_err_log("MIC up: release REFUSED by the CIC:", h, err); up_rel_failed("MIC up: release refused, try"); return 1; }
    if (g_mr.st == MR_REL && !build) { alog_val(g_mic_rt == MRT_UP ? "MIC up: release ack" : "MIC route 0x31 release ack", ok); if (!ok) mic_err_log("MIC route 0x31 release error:", h, err); mr_set(MR_RELDONE); return 1; }
    if (g_mr.st == MR_C4 && build) { alog_val("MIC audio C4 again ack", ok); if (!ok) mic_err_log("MIC audio C4 again error:", h, err); mr_set(MR_IDLE); return 1; }
    return 0;
}
static int mic_route_busy() {
    return g_mr.st != MR_IDLE && (unsigned long)(mono_ms() - g_mr.t) < 8000UL;
}
/* route=up, review mic2 M1: the stopping player keeps ticking until 0x2E/0x58 is given back (NativeBackend::held), at most 3 s
   after the stop request. joint1: only the ticks and the release of C4 wait, never the screen: layer, sink and video
   connection are given back first. mic_route_busy() counts from the last state change, so it does not fit here. */
static int mic_up_stop_wait() {
    static long told = 0; long stop = g_iba.issued_at[IBA_STOP];
    if (!g_mic_up || !g_iba.stopping || g_mr.st == MR_IDLE) return 0;
    if ((unsigned long)(mono_ms() - stop) < 3000UL) return 1;
    if (g_mr.st == MR_HELD ? g_up.rel && g_up.rel < 3 : g_mr.st == MR_REL && g_up.rel > 1) return 1;   /* review J2: a release is retried */
    if (told != stop) { told = stop; alog_val("MIC up: not released 3 s after the stop, given up, conn", g_up.conn); }
    return 0;
}
typedef int (*MrConnection)(void*, unsigned short, unsigned short);
static int mr_issue(int build, unsigned short id) {
    unsigned h = iba_handle();
    int rc = build ? ((MrConnection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), (unsigned short)h, id)
                   : ((MrConnection)iba_a(0x08b9d460UL))(iba_off(g_iba_cm, 0x760), (unsigned short)h, id);
    if (g_logs) { char b[80]; unsigned n = put_str(b, 0, build ? "MIC build connection " : "MIC release connection ");
        n = put_int(b, n, id); n = put_str(b, n, " rc="); n = put_int(b, n, rc); b[n] = 0; alog(b); }
    g_mr.h = h;
    return rc;
}
static void mic_route_reset() {
    up_gate(0);
    /* review S1: a 0x2E/0x58 still held (display stopped before up_tick could release it) is released
       here; libcicaa already stopped FABNavi (picture not shown / gate closed) */
    if (g_mic_rt == MRT_UP && g_up.conn && (g_mr.st == MR_HELD || g_mr.st == MR_REQ) && g_iba_cm && pthread_self() == g_iba_tid) {
        alog_val("MIC up: display start, releasing leftover conn", g_up.conn);
        g_up.rel = 0; up_release(mono_ms());
        g_up.want = g_up.tries = 0; g_up.retry = 0; g_mr.retry = 0; g_mr.block = 0; g_mr.c4 = 0; g_ptt_cic_voice = 0;
        if (g_aa_mic_routed) g_aa_mic_routed(0);
        if (g_mic_on) { int on = mic_cfg_on(); if (!on) alog("MIC plugin cfg: mic.txt no longer on -> kept as at start"); }
        return;
    }
    g_up.conn = g_up.want = g_up.tries = g_up.rel = 0; g_up.retry = 0;
    g_mr.st = MR_IDLE; g_mr.retry = 0; g_mr.block = 0; g_mr.c4 = 0; g_ptt_cic_voice = 0;
    if (g_aa_mic_routed) g_aa_mic_routed(0);
    /* v4.6.3: mic.txt route/hold/stop/early again at each display start (v4.6.2 read them only
       at HmiMain start: a settings package installed without reboot was silently ignored) */
    if (g_mic_on) { int on = mic_cfg_on(); if (!on) alog("MIC plugin cfg: mic.txt no longer on -> kept as at start"); }
}
/* mic-up1218 route=up (upstream josemalm32 AAPlugin speech_apply/ptt_hook, 8b68042..c7ea6c9):
 * libcicaa level 1 (phone mic open, 4 s after it closed) or the first 2.5 s after a PTT START
 * (before the phone even opens channel 7) -> 0x2E = eSRC_MIC (MicrophoneInput 26/00/01) -> eSNK_SDS;
 * level 2 (AA voice: assistant answer / navigation prompt on ch5) -> 0x58 = eSRC_NAV_AUTO (enum 33,
 * FBlock 52/00/01) -> speakers (amp 22/01/04), played on FABNavi. One connection at a time; refused ->
 * 3 tries 1 s apart per target; no ACK in 5 s -> released. FABNavi gate opens only on the 0x58 ACK and
 * closes one tick (~250 ms) BEFORE 0x58 is released. C4 again only when no speech target is left. */
static void up_tick(int playing, int stopping, long now, int c4ok) {
    int lvl = g_aa_speech_want ? g_aa_speech_want() : 0;
    int early = !lvl && g_ptt_ms && !g_ptt_stopped && (unsigned long)(now - g_ptt_ms) < 2500UL;
    int target = !(playing && !stopping && g_live_disp) ? 0 : (lvl == 2 && !g_mic_nofab) ? 0x58 : (lvl || early) ? 0x2e : 0;
    if (!g_aa_speech_want || !g_aa_voice_conn) target = 0;          /* older libcicaa: no level, no gate -> nothing */
    if (target != g_up.want) {
        g_up.want = target; g_up.tries = 0; g_up.retry = 0;
        if (g_logs) {
            char b[96]; unsigned n = put_str(b, 0, "MIC up: target conn "); n = put_int(b, n, target);
            n = put_str(b, n, " level="); n = put_int(b, n, lvl); n = put_str(b, n, " early="); n = put_int(b, n, early);
            n = put_str(b, n, " ms_after_ptt="); n = put_int(b, n, g_ptt_ms ? (int)(now - g_ptt_ms) : -1); b[n] = 0; alog(b);
        }
    }
    switch (g_mr.st) {
    case MR_IDLE:
        if (g_mr.c4 && (!target || g_up.tries >= 3)) {
            g_mr.c4 = 0;
            if (c4ok) { alog("MIC up: speech over -> audio C4 again"); if (mr_issue(1, 0xc4)) mr_set(MR_C4); }
            else alog("MIC up: speech over, C4 again skipped (AA not shown/left, stopping or BT Audio)");
            break;
        }
        if (target && g_up.tries < 3 && now - g_up.retry >= 0) {
            g_up.conn = target;
            if (mr_issue(1, (unsigned short)target)) mr_set(MR_REQ);
            else { g_up.tries++; g_up.retry = now + 1000; alog_val("MIC up: request not sent, tries", g_up.tries); }
        }
        break;
    case MR_REQ:            /* no answer in 5 s (or the display stops meanwhile): release, to be safe */
        if (!target || (unsigned long)(now - g_mr.t) > 5000UL) {
            if (target) { g_up.tries++; g_up.retry = now + 1000; alog_val("MIC up: no ACK in 5 s -> release, conn", g_up.conn); }
            up_release(now);
        }
        break;
    case MR_HELD:
        if (target == g_up.conn && !g_up.rel) break;          /* a failed release goes on (review J2) */
        if (g_up.gate) { up_gate(0); break; }                  /* FABNavi closes first; 0x58 goes next tick */
        /* review B1: handshake, not timing: 0x58 only goes once the helper has closed FABNavi (max 1 s) */
        if (g_up.conn == 0x58 && g_aa_voice_busy && g_aa_voice_busy()) {
            if ((unsigned long)(now - g_up.closed) < 1000UL) break;
            alog("MIC up: helper still on FABNavi 1 s after the gate closed -> releasing 0x58 anyway");
        }
        up_release(now);
        break;
    case MR_REL:
        if ((unsigned long)(now - g_mr.t) > 5000UL) { alog("MIC up: release: no answer"); mr_set(MR_RELDONE); }
        break;
    case MR_RELDONE:
        g_up.conn = 0; g_up.rel = 0; g_mr.c4 = 1; mr_set(MR_IDLE);   /* C4 again once no speech target is left */
        break;
    case MR_C4:
        if ((unsigned long)(now - g_mr.t) > 5000UL) { alog("MIC audio C4 again: no answer"); mr_set(MR_IDLE); }
        break;
    }
}
/* auto_tick (HMI thread), every ~250 ms while the player runs */
static void mic_tick(int playing, int stopping) {
    if (!g_mic_on || !g_e61 || !g_iba.ready || !g_iba_cm || pthread_self() != g_iba_tid) return;
    long now = mono_ms();
    /* v4.6.2: own route also for 4 s after a PTT press (before the phone opens the mic: the
       first words are not lost); cic path: the CIC builds 0x31 itself, the plugin never does */
    int early = g_mic_early && g_ptt_ms && (unsigned long)(now - g_ptt_ms) < 4000UL;
    int own = g_mic_rt != MRT_NONE && !g_mic_cic;
    int want = own && playing && !stopping && g_live_disp && ((g_aa_mic_route && g_aa_mic_route()) || early);
    /* rc2 review: also only while the user is in AA (no focus loss: phone call / popup / RADIO
       key). The poll thread stops the display up to ~1 s after a focus loss; in that window a
       C4 build must not compete with the CIC's own source (the display stop releases C4 anyway,
       and the next display start requests it again). */
    int c4ok = playing && !stopping && g_live_disp && g_live_user && !g_focus_left && g_iba_keep_audio &&
               g_iba.result[IBA_AUDIO] == 1 && !g_iba.sent[IBA_RELEASE];
    if (g_mic_rt == MRT_UP) { up_tick(playing, stopping, now, c4ok); return; }
    if (!want) g_mr.block = 0;                     /* mic cycle over: the next one may ask again */
    int blocked = g_mr.block && g_mr.st == MR_IDLE; /* only stops a NEW request; REQ/HELD use want */
    /* cic path: the BMW speech dialog had 0x31; once the phone's voice session is over and 3 s
       passed, C4 is connected again (same reason as above) */
    if (g_ptt_cic_voice && (unsigned long)(now - g_ptt_ms) > 3000UL && !(g_aa_voice && g_aa_voice())) {
        g_ptt_cic_voice = 0; g_mr.c4 = 1;
    }
    if (g_mic_cic && g_aa_mic_routed) g_aa_mic_routed(g_ptt_ms && (unsigned long)(now - g_ptt_ms) < 30000UL);
    switch (g_mr.st) {
    case MR_IDLE:
        if (g_mr.c4) {
            g_mr.c4 = 0;
            if (c4ok) { alog("MIC speech request over -> audio C4 again"); if (mr_issue(1, 0xc4)) mr_set(MR_C4); }
            else alog("MIC speech request over, C4 again skipped (AA not shown/left, stopping or BT Audio)");
            break;
        }
        if (want && !blocked && now - g_mr.retry >= 0) {
            if (mr_issue(1, (unsigned short)g_mic_rid)) mr_set(MR_REQ); else g_mr.retry = now + 10000;
        }
        break;
    case MR_REQ:            /* no answer (or the display stops meanwhile): release, to be safe */
        if (!want || (unsigned long)(now - g_mr.t) > 5000UL) { mr_issue(0, (unsigned short)g_mic_rid); mr_set(MR_REL); }
        break;
    case MR_HELD:
        if (!want) { mr_issue(0, (unsigned short)g_mic_rid); mr_set(MR_REL); }
        break;
    case MR_REL:
        if ((unsigned long)(now - g_mr.t) > 5000UL) { alog("MIC route 0x31 release: no answer"); mr_set(MR_RELDONE); }
        break;
    case MR_RELDONE:        /* AA Audio: C4 is still ours (not released yet) -> connect it again */
        if (g_iba_keep_audio && g_iba.result[IBA_AUDIO] == 1 && !g_iba.sent[IBA_RELEASE]) {
            if (mr_issue(1, 0xc4)) mr_set(MR_C4); else mr_set(MR_IDLE);
        } else mr_set(MR_IDLE);
        break;
    case MR_C4:
        if ((unsigned long)(now - g_mr.t) > 5000UL) { alog("MIC audio C4 again: no answer"); mr_set(MR_IDLE); }
        break;
    }
}
/* ---- voice key (PTT) ---- */
static const unsigned long kPttHandler = 0x08924118UL, kPttGetter = 0x089240c8UL;
static const unsigned long kPttValid = 0x08a6ce38UL, kPttDecode = 0x08924714UL;
/* HmiMain 4.6.11 bytes 0x08924118..0x089241eb: handler code + its literal pool */
static const unsigned long kPttCode[53] = {
    0x2f962f86UL, 0x2fe62fc6UL, 0xc7284f22UL, 0x3c0cdc27UL, 0x69436ef3UL, 0x8f062558UL,
    0xe5046853UL, 0x0103d124UL, 0xa03ce600UL, 0x61530009UL, 0x61107108UL, 0x880e601cUL,
    0xe10e8d28UL, 0x8d053017UL, 0x880c880fUL, 0x64938906UL, 0xe50ba02aUL, 0x64938923UL,
    0xe50ba026UL, 0x0103d119UL, 0x6483e500UL, 0x757c6593UL, 0x0103d117UL, 0x2008e603UL,
    0xe0008d1dUL, 0xd1156493UL, 0xe5010103UL, 0x74506493UL, 0x0103d113UL, 0x64936593UL,
    0xd1127470UL, 0x65930103UL, 0xe001a00dUL, 0x0103d110UL, 0xa0080009UL, 0xd10f0009UL,
    0x00090103UL, 0x0009a003UL, 0x0103d10dUL, 0x6fe3e600UL, 0x6ef64f26UL, 0x69f66cf6UL,
    0x68f6000bUL, 0x00436e28UL, 0x00148262UL, 0x00148cceUL, 0x0000059eUL, 0x00148cb4UL,
    0xfffb910eUL, 0xfffb9104UL, 0x00149546UL, 0x0014953cUL, 0x001481e6UL
};
typedef int (*PttValid)(void*, int);
typedef int (*PttDecode)(void*, void*, int);
static struct { unsigned long* slot; unsigned long orig; } g_ptt = {0, 0};
static volatile int g_ptt_last = 0;
static int g_ptt_cic_press = 0;                /* the CIC got the last press (AA not shown, or cic path) */
/* v4.6.2: press = start the assistant (KEYCODE_SEARCH), or, while the AA voice session is
   active (phone voice session START..END, mic open or the answer still playing, libcicaa
   cicaa_voice_active), the stop key (stop=..., default KEYCODE_BACK) = toggle. Returns 1
   when the press starts the assistant (the cic path then lets the CIC see the press too). */
static int ptt_seen(int v, int to_aa) {
    int was = g_ptt_last; g_ptt_last = v;
    if (v == was) return 0;                                /* the 2nd and 3rd proxy instance */
    alog_val(to_aa ? "PTT -> AA, value" : "PTT (CIC voice control), value", v);
    if (!(to_aa && v && !was && g_aa_input)) return 0;
    int active = g_aa_voice ? g_aa_voice() : 0;
    alog_val("PTT voice session active (0 = start assistant, 1 = stop it)", active);
    /* rc1 review: STOP only right after our own START (< 120 s, no STOP since). A stale libcicaa
       state (no VOICE_SESSION END from the phone: 60 s window) or a navigation prompt on ch5
       must not swallow presses: the next press after a STOP always starts the assistant again. */
    if (active && (!g_ptt_ms || g_ptt_stopped || (unsigned long)(mono_ms() - g_ptt_ms) >= 120000UL)) {
        alog("PTT voice active but no own START before (or already stopped) -> START");
        active = 0;
    }
    if (active && g_mic_stopkey) {
        g_aa_input(CICAA_IN_KEY, g_mic_stopkey, 1);
        g_aa_input(CICAA_IN_KEY, g_mic_stopkey, 0);
        alog_val("PTT -> AA voice STOP, keycode", g_mic_stopkey);
        g_ptt_stopped = 1;
        return 0;
    }
    g_ptt_stopped = 0;
    g_ptt_ms = mono_ms(); if (!g_ptt_ms) g_ptt_ms = 1;
    g_aa_input(CICAA_IN_KEY, 84, 1);                       /* KEYCODE_SEARCH */
    g_aa_input(CICAA_IN_KEY, 84, 0);
    alog("PTT -> AA voice START, keycode 84");
    return 1;
}
static int ptt_hook(void* self, void* msg) {
    MsgHandler orig = (MsgHandler)g_ptt.orig;
    int status = msg && ((const unsigned char*)msg)[8] == 12;
    int to_aa = status && g_mic_on && g_aa_input && g_aa_busy && g_aa_busy() && aa_input_mode();
    if (!to_aa) {                                          /* the CIC as always */
        int rc = orig(self, msg), v = 0;
        if (status && (((ZGetI)kPttGetter)(self, &v) & 0xff)) { ptt_seen(v, 0); if (v) g_ptt_cic_press = 1; }
        return rc;
    }
    int v = 0, was = g_ptt_last, start;
    ((PttValid)kPttValid)(self, 0);                        /* as the handler, without notify */
    if (!((PttDecode)kPttDecode)(msg, (char*)self + 124, 3)) return 0;
    ((PttValid)kPttValid)(self, 1);
    v = *(const int*)((const char*)self + 124);
    start = ptt_seen(v, 1);
    /* Who has this press? Kept over the release, which comes once per proxy (0425f80). v4.6.2 cic path: a
       START press goes to the CIC too, so the BMW voice activation builds 0x31 itself (the CIC's own
       request is the one it accepts). A press the CIC got before AA took the input keeps its release (K1). */
    if (v && !was) g_ptt_cic_press = g_mic_cic && start;
    if (g_mic_cic && start) g_ptt_cic_voice = 1;
    if (g_ptt_cic_press) {
        /* The message is a stream already read by the decode above: the CIC handler would decode an empty
           one and notify nobody (as for MENU, 0e31402, REVIEW-keys1 7), so do only the rest of it, its two
           notify calls (same as the push handler's: this+80, this+112). */
        zbe_push_notify(self);
        alog_val("PTT given to the CIC too, value", v);
    }
    return 1;
}
static void ptt_install(void* self) {
    g_mic_on = mic_cfg_on();
    alog_val("mic.txt on", g_mic_on);
    if (!g_mic_on || !g_e61 || !self) { g_mic_on = g_mic_on && g_e61; return; }
    unsigned long* vt = (unsigned long*)dlsym(self, "_ZTVN22CPxyControlElementsMFL11CPTTButton1E");
    unsigned long* slot = vt ? vt + 8 : 0;                 /* vtable symbol + 32 bytes = slot 6 */
    const unsigned long* code = (const unsigned long*)kPttHandler;
    const unsigned long* g = (const unsigned long*)kPttGetter;
    int ok = slot && *slot == kPttHandler && g[0] == kKeyGetterSig[0] && g[1] == kKeyGetterSig[1] && g[2] == kKeyGetterSig[2];
    for (unsigned i = 0; ok && i < 53; ++i) ok = code[i] == kPttCode[i];
    if (ok) { g_ptt.orig = *slot; g_ptt.slot = slot; *slot = (unsigned long)&ptt_hook; }   /* one aligned store */
    alog_val("PTT hook", ok ? 1 : slot ? (int)*slot : 0);
}
static void ptt_restore() {
    up_gate(0);                                            /* mic-up1218: no FABNavi writes once the plugin is gone */
    if (g_ptt.slot) { *g_ptt.slot = g_ptt.orig; g_ptt.slot = 0; }
}

/* v4.6-net: aapnetd = USB-Ethernet maintenance link (docs/NET.md). Started once per HmiMain
 * process from a detached thread, so create() is never delayed: the thread spawns
 * "aapnetd start" (it closes HmiMain's descriptors, detaches with procmgr_daemon, lowers its
 * priority, waits 20 s and only then touches USB/io-net) and reaps that first process.
 * Not started without the binary + key, or when net.txt says "off". */
static int g_netd_started = 0;
static void* netd_thread(void*) {
    int pid = spawnl(P_NOWAIT, AAP_NETD, AAP_NETD, "start", (char*)0);
    alog_val("aapnetd spawn pid", pid);
    if (pid > 0) {
        int st = 0, r;
        while ((r = waitpid(pid, &st, 0)) < 0 && errno == EINTR) {}
        alog_val(r == pid ? "aapnetd detached, status" : "aapnetd waitpid failed", r == pid ? st : errno);
    }
    return 0;
}
static int net_off() {
    char b[16]; int f = open(AAP_NET_TXT, 0), n;
    if (f < 0) return 0;
    n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return 0;
    b[n] = 0;
    int i = 0; while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n')) ++i;
    return (b[i] == 'o' || b[i] == 'O') && (b[i + 1] == 'f' || b[i + 1] == 'F');
}
static void netd_start() {
    if (g_netd_started) return;
    g_netd_started = 1;
    if (!file_exists(AAP_NETD) || !file_exists(AAP_NET_KEY)) { alog("aapnetd not installed"); return; }
    if (net_off()) { alog("aapnetd off (net.txt)"); return; }
    if (spawn(&netd_thread) != 0) alog("aapnetd: thread not created");
}

extern "C" void* aap_create(bmw::IDispatcher& dispatcher, const char* name,
                            const bmw::Bundle& dependencies, const bmw::Bundle& parameters) {
    if (!name || !*name) return 0;
    bmw::PluginApp* app = new bmw::PluginApp(dispatcher, bmw::BasicString<char>(name), dependencies, parameters);
    if (!app) return 0;
    g_poll_quit = 0;   /* a previous destroy in this process stopped the poll thread */
    g_logs = file_exists(AAP_LOGS_ON);
    if (!g_lg_mtx_ok) g_lg_mtx_ok = pthread_mutex_init(g_lg_mtx, 0) == 0;
    if (g_logs) alog_start();   /* mutex always (the Logging button may switch logs on later), thread if logging */
    if (g_logs) {   /* the logs dir used to be created only on Connect: create() left no trace */
        mkdir(AAP_LOGDIR, 0755);
        char b[112]; unsigned n = put_str(b, 0, "=== create AAPlugin " AAP_VERSION " name="); n = put_str(b, n, name); b[n] = 0; alog(b);
    }
    add(app, ACTION_CONNECT, &onConnect);
    add(app, ACTION_DISCONNECT, &onDisconnect);
    add(app, ACTION_ZOOM, &onZoom);
    add(app, ACTION_AUDIO, &onSwitchAudio);
    add(app, ACTION_LOGS, &onLogs);
    int input = input_install(app);   /* 1 = Map handlers (E9x), 2 = Parcel handlers (4.6.11) */
    alog_val("input handlers", input);
    location_init(app);
    g_hmi_tid = pthread_self();
    g_ui_ready = (pthread_mutex_init(g_ui_mtx, 0) == 0);
    g_app = app;
    auto_runtime_init();
    iba_capture_pu();     /* HMI ProcUnit of the loading thread, for native calls */
    alog("create done");
    netd_start();         /* v4.6-net, detached; never blocks create() */
    /* No updateModel here: the adapter is not started yet (XML text= is the prefix). */
    return app;
}

extern "C" void aap_destroy(void* app) {
    if (!app) return;
    g_poll_quit = 1;   /* the poll thread sleeps 1 s per pass: wait up to 3 s */
    for (int i = 0; i < 30 && g_poll_alive; ++i) { struct timespec t = {0, 100000000}; nanosleep(&t, 0); }
    keys_restore();
    auto_runtime_shutdown();
    hud_unhook();
    alog_stop();
    if (g_iba_target_live && pthread_self() == g_iba_tid) {
        typedef void (*Dtor)(void*); ((Dtor)iba_a(0x08d6ed6cUL))(g_iba_target); g_iba_target_live = 0;
    }
    g_app = 0;
    typedef void (*DeletingDestructor)(void*);
    DeletingDestructor* nativeVtable = *reinterpret_cast<DeletingDestructor**>(app);
    nativeVtable[1](app);   /* native deleting destructor: framework allocator + cleanup */
}

extern "C" {
struct CicPluginAppInfo {
    unsigned int opaque[3];
    void* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&);
    void (*destroy)(void*);
};
typedef char descriptor_must_be_20_bytes[sizeof(CicPluginAppInfo) == 20 ? 1 : -1];
CicPluginAppInfo pluginAppInfo = {{0, 0, 0}, &aap_create, &aap_destroy};
}
