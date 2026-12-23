#!/usr/bin/env python3
"""Replay of a car log through the real code: "NAV rx" lines -> aa_hud.h -> hud_send_tick() -> model of the HUD terminal.
  hud_replay.py <repo> <cicaa.log> [first line of a session or route to print]
Every 250 ms the display is compared with a table written independently of aa_hud.h (EXPECT below): it must show a state the phone
described within the last 1.5 s, and nothing when there is nothing to show. Needs MBEDTLS_DIR like run_host_tests.sh."""
import os, re, subprocess, sys, tempfile, collections
R, LOG = sys.argv[1], sys.argv[2]
START = int(sys.argv[3]) if len(sys.argv) > 3 else 0
HERE = os.path.dirname(os.path.abspath(__file__))
# ---- log -> events
ev, sess, base, last = [], 0, 0.0, 0.0
nav = re.compile(r'\[\s*([\d.]+)\] NAV rx #(\d+) id=0x(\w+) \S+ len=\d+: ?(.*)')
foc = re.compile(r'\[\s*([\d.]+)\] V49 video focus -> (\w+)')
for no, l in enumerate(open(LOG, errors='replace'), 1):
    m, f = nav.match(l), foc.match(l)
    if f and sess: last = max(last, base + float(f[1])); ev.append((last, no, 'P', f[2] == 'PROJECTED', ''))
    if not m: continue
    t = float(m[1])
    if m[2] == '1':
        if sess: ev.append((last + 0.5, no, 'E', 0, ''))
        base = last + 60 - t; sess += 1; ev.append((base + t - 0.1, no, 'B', 0, ''))
    last = max(last, base + t)
    s = re.match(r'1="(.*)" (?=2=)', m[4])
    ev.append((last, no, m[3], {int(a): int(b) for a, b in re.findall(r'(\d)=(\d+)', m[4][s.end():] if s else m[4])}, s[1] if s else ''))
ev.append((last + 0.5, 0, 'E', 0, ''))
def pb(d):
    o = bytearray()
    for k, v in d.items():
        o.append(k << 3)
        while v > 127: o.append(v & 127 | 128); v >>= 7
        o.append(v)
    return o.hex()
# ---- program: the tick and terminal model of hud_send_host_test.py with another main
sys.argv = ['x', R]
ns = {'__name__': 'model', '__file__': HERE + '/hud_send_host_test.py'}
exec(compile(open(HERE + '/hud_send_host_test.py').read(), 'hud_send_host_test.py', 'exec'), ns)
code = ns['test'].replace('@CUT@', ns['part']).replace('@STATE@', ns['state'])
code = code[:code.index('int main() {')].replace('static void alog(const char* s) { printf("  log %s\\n", s); }', 'static void alog(const char*) {}') + r'''
extern "C" { int cicaa_hud(int*, char*, char*); void rp_time(unsigned long long); void rp_tick(); void rp_end(); void rp_begin(); void rp_proj(int); void rp_nav(int, const unsigned char*, unsigned); }
int main() {
    char k[8], hex[256]; double t, now = 0; int v;
    g_aa_hud = cicaa_hud; g_hud_send = 1; rg(1, 0);
    g_hud_ar.frame = 1; g_hud_ar.road = 2; g_hud_ar.dist = 3; g_hud_ar.a = 4; g_hud_ar.b = 5; g_hud_ar_ok = 1; tip[4] = tip[5] = -1;
    while (scanf("%lf %7s %d %255s", &t, k, &v, hex) == 4) {
        for (; now + 0.25 <= t; ) { now += 0.25; rp_time((unsigned long long)(now * 1e6)); rp_tick(); tick(1, 1);
            int s = vis[4] ? 4 : 5; printf("D %.2f %d %d %d %d [%s] [%s]\n", now, vis[1], polys[s], tip[s], g_hud_q.at < g_hud_q.n, text[3], text[2]); }
        rp_time((unsigned long long)(t * 1e6));
        if (k[0] == 'B') rp_begin(); else if (k[0] == 'E') rp_end(); else if (k[0] == 'P') rp_proj(v);
        else { unsigned char b[128]; unsigned n = 0, x; for (const char* h = hex; h[0] && h[1] && sscanf(h, "%2x", &x) == 1; h += 2) b[n++] = (unsigned char)x; rp_nav((int)strtol(k, 0, 16), b, n); rp_tick(); }
    }
    printf("S %d %d %u\n", g_bad, g_sent, g_hud_refused); return g_bad != 0;
}
'''
# "-" = empty argument for scanf
inp = ''.join('%.3f %s %d %s\n' % (t, k, int(d) if k == 'P' else 0, (pb(d) or '-') if k.startswith('8') else '-') for t, _, k, d, _x in ev)
MB = os.environ.get('MBEDTLS_DIR', R + '/third_party/mbedtls')
with tempfile.TemporaryDirectory() as t:
    open(t + '/t.cpp', 'w').write(code)
    inc = ['-I' + R + '/src/' + d for d in ('libcicaa', 'common', 'plugin')] + ['-I' + MB + '/include']
    subprocess.check_call(['gcc', '-std=gnu99', '-w', '-pthread', '-c', '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>', *inc, '-o', t + '/l.o', HERE + '/hud_replay_lib.c'])
    subprocess.check_call(['g++', '-std=gnu++11', '-w', '-pthread', *inc, '-o', t + '/t', t + '/t.cpp', t + '/l.o', '-Wl,--unresolved-symbols=ignore-all'])
    out = subprocess.run([t + '/t'], input=inp, capture_output=True, text=True).stdout.splitlines()
assert out[-1].startswith('S 0 '), out[-1] + str([x for x in out if x.startswith('FAIL')][:3])
# ---- independent expectation: (heading or None = no arrow head, kind of drawing) per AA event
HEAD = {3: 45, 7: 45, 8: 45, 9: 45, 4: 90, 5: 135, 6: 180}
def expect(f):
    ty, side, ang = f.get(3, 0), f.get(2, 0), f.get(6, 0)
    if ty in HEAD: return (HEAD[ty] if side == 2 else 360 - HEAD[ty], 'arrow') if side in (1, 2) else None
    if ty in (2, 14) or ty == 10 and side == 3: return (0, 'arrow') if ang in (0, 180) else None
    if ty == 10: return (45 if side == 2 else 315, 'arrow') if side in (1, 2) else None
    if ty in (11, 12, 13): return ((180 - ang) % 360 if ang and side == 2 else ang - 180 if ang and side == 1 else -1, 'ring')
    return (-1, 'dest') if ty == 19 else (-1, 'start') if ty == 1 else None
def dist(d):
    u, e = d.get(4, 0), d.get(3, 0)
    s = '%d.%d' % (e // 1000, e % 1000 // 100) if u in (3, 5) or u in (2, 4) and e % 1000 >= 100 else str(e // 1000)
    return s + ' ' + {1: 'm', 2: 'km', 3: 'km'}[u]
KIND = {1: 'start', 2: 'arrow', 3: 'arrow', 4: 'arrow', 9: 'ring', 11: 'ring'}     # by number of pieces; dest = ring + block = 9 without a head
states, turn, on, proj, cur = [(0, None, 0, '')], None, True, True, None
def push(t, s, no, name): states.append((t, s, no, name))
tdist = None
for t, no, k, d, name in ev:
    if k == 'B': turn, on, proj, cur = None, True, True, None
    elif k == 'E': cur = None
    elif k == 'P': proj = d
    elif k == '8003':
        on = d.get(1) == 1
        if not on: turn = cur = None
    elif k == '8004' and on: turn = (d, name)
    elif k == '8005' and turn and on:
        if tdist and cur and t - tdist > 10: push(tdist + 10, None, no, '')
        x = expect(turn[0]); tdist = t
        cur = x and (x[0], x[1], dist(d), str(turn[0].get(5) or '') if x[1] == 'ring' else '')
        cur_n = (no, turn[1], turn[0], d)
    if states[-1][1] != (cur if proj else None) or cur: push(t, cur if proj else None, no, (cur_n if cur else ''))
i, wrong, shown, lines, combos = 0, [], 0, [], collections.Counter()
nstale = 0
for l in out[:-1]:
    m = re.match(r'D ([\d.]+) (\d) (\d+) (-?\d+) (\d) \[(.*?)\] \[(.*?)\]', l); t = float(m[1])
    while i + 1 < len(states) and states[i + 1][0] <= t: i += 1
    j, ok = i, False
    if m[2] == '0': see = None
    else:
        n = int(m[3]); kind = 'dest' if n == 9 and m[4] == '-1' and not m[7] and 'dest' in str(states[max(0, i - 8):i + 1]) else KIND.get(n, '?')
        see = (int(m[4]), kind, m[6], m[7]); shown += 1
    while True:
        s = states[j]; e = s[1]
        if j == i and e and t - s[0] > 10: e = None; nstale += 1
        if e == see or e and see and e[1:] == see[1:] and (e[0] == see[0] or min(e[0], see[0]) >= 0 and abs((e[0] - see[0] + 540) % 360 - 180) <= 11): ok = True; break
        if j == 0 or t - s[0] > (1.5 if m[5] == '0' else 3): break   # queue open: the picture before, never a mix
        j -= 1
    # before the first picture: the 3 s wait for the new proxy
    if not ok and shown: wrong.append((l, states[max(0, i - 1):i + 1]))
    if see and (not lines or lines[-1][1] != see): lines.append((t, see, states[i][2], states[i][3]))
    elif not see and lines and lines[-1][1]: lines.append((t, None, states[i][2], ''))
print('%d sessions, %d nav events, %d display checks, %d with something shown, %d commands' % (sess, sum(e[2].startswith('8') for e in ev), len(out) - 1, shown, int(out[-1].split()[2])))
if START:
    go, prev = False, None
    A = {0: 'up', 45: 'slight right', 90: 'right', 135: 'sharp right', 180: 'u-turn', 225: 'sharp left', 270: 'left', 315: 'slight left', -1: 'no arrow'}
    for t, s, no, x in lines:
        if no >= START: go = True
        if not go: continue
        if s is None: print('%9.1f  -- blank --' % t); break
        k = (s[0], s[1], s[3], x[1] if x else '')
        if k != prev: print('%9.1f  %-5s %-12s exit %-2s "%s"   | log line %d type %s side %s angle %s  %s' % (t, s[1], A.get(round(s[0] / 45) * 45 % 360 if s[0] >= 0 else -1), s[3] or '-', s[2], no, x[2].get(3), x[2].get(2), x[2].get(6), x[1])) if x else None
        prev = k
for w in wrong[:5]: print('WRONG', w)
if wrong: sys.exit('HUD REPLAY: %d wrong states' % len(wrong))
print('HUD REPLAY OK')
