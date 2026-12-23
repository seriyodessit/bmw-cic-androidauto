#!/usr/bin/env python3
"""onset.py <cicaalive.log>: for each DSP session where the shown rate leaves / returns to the sent rate,
print the time since our clock start and the number of frames sent (docs/V4.6.8-PTS.md)."""
import re, statistics, sys

def sessions(lines):
    cur = None
    for i, l in enumerate(lines):
        m = re.match(r'\s*(\d+\.\d+) (.*)', l)
        if not m: continue
        t, x = float(m[1]), m[2]
        if ' start pid' in x or x.startswith('=== DSP session'):
            if cur: yield cur
            cur = dict(line=i + 1, clk=None, t0=t, rows=[], stat=[]) if x.startswith('===') else None
        if not cur: continue
        if 'live PTS' in x: cur['clk'] = t
        m = re.match(r'STAT frames=(\d+)', x)
        if m: cur['stat'].append((t, int(m[1])))
        m = re.match(r'V4 VID in=\S+ fps sent=([\d.]+) shown=([\d.]+)', x)
        if m: cur['rows'].append((t, float(m[2])))
    if cur: yield cur

T, N = [], []
for s in sessions(open(sys.argv[1], errors='replace').read().split('\n')):
    r, fast = s['rows'], 0
    clk = s['clk'] or s['t0'] + .9          # .9: 'live PTS' line lost in one log
    for k in range(5, len(r) - 3):
        t, sh = r[k]; nxt = [z[1] for z in r[k + 1:k + 3]]
        if not fast and sh > 32 and min(nxt) > 45: w = (sh - 25) / 35
        elif fast and sh < 52 and max(nxt) < 40: w = (60 - sh) / 35
        else: continue
        w = min(1, max(0, w)); fast ^= 1
        t -= w                              # rate change inside this 1 s window
        a, b = [z for z in s['stat'] if z[0] <= t][-2:]     # frame counter lines, every 5 s: extrapolate the last one
        f = b[1] + (t - b[0]) * (b[1] - a[1]) / (b[0] - a[0]); t -= clk
        if fast and not any(z is s for z in T): T.append(s); N.append((t, f))
        print('line %6d  %s  %.1f s  %d frames sent' % (s['line'], 'BREAK ' if fast else 'normal', t, f))
for name, v in (('seconds', [a for a, _ in N]), ('frames', [b for _, b in N])):
    if len(v) > 1: print('first break, %d sessions, %s: %.1f .. %.1f, stdev %.1f (%.3f %%)' % (len(v), name, min(v), max(v), statistics.stdev(v), 100 * statistics.stdev(v) / statistics.mean(v)))
