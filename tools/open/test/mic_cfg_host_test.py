#!/usr/bin/env python3
"""v4.6.2-mic host test: the plugin's mic.txt token parser (AAPlugin.cpp tok() + the route/hold/
stop expressions of mic_cfg_on) is cut out of the source, compiled with gcc and run on sample
mic.txt contents. usage: mic_cfg_host_test.py <AAPlugin.cpp>"""
import os, re, subprocess, sys, tempfile
src = open(sys.argv[1]).read()
tok = re.search(r'static int tok\(const char\* b, const char\* t\) \{.*?\n\}\n', src, re.S).group(0)
body = src[src.index('static int mic_cfg_on() {'):]
body = body[:body.index('\n}\n')]
expr = re.search(r'(g_mic_rt = .*?;)\s*(g_mic_hold = .*?;)\s*(g_mic_stopkey = .*?;)\s*(g_mic_nofab = .*?;)', body, re.S)
assert expr, 'route/hold/stop expressions not found'
enum = re.search(r'enum \{ MRT_NONE.*?\};', src).group(0)
cases = [  # mic.txt (already lower case, after "on") -> route hold stopkey nofab
    ('on', 1, 0, 4), ('on route=auto', 3, 1, 4), ('on route=cic stop=search', 2, 1, 84),
    ('on noroute', 0, 0, 4), ('on route=none hold', 0, 1, 4), ('on voice=2,route=auto,stop=off', 3, 1, 0),
    ('on xroute=cic', 1, 0, 4), ('on stop=home dump', 1, 0, 3), ('on threshold', 1, 0, 4),
]
cases = [c + (0,) for c in cases] + [   # mic-up1218: route=up (hold implied), up-nofab / nofab
    ('on route=up dump', 4, 1, 4, 0), ('on route=up-nofab dump', 4, 1, 4, 1), ('on route=up nofab', 4, 1, 4, 1),
    ('on nofab', 1, 0, 4, 0), ('on xroute=up', 1, 0, 4, 0), ('on route=upx', 4, 1, 4, 0),
]
c = ['#include <stdio.h>', enum, tok.replace('static int tok', 'static int tok'),
     'static int g_mic_rt, g_mic_hold, g_mic_stopkey, g_mic_nofab;',
     'static int run(const char* p, int r, int h, int k, int f) {', expr.group(1), expr.group(2), expr.group(3), expr.group(4),
     ' if (g_mic_rt != r || g_mic_hold != h || g_mic_stopkey != k || g_mic_nofab != f) { printf("BAD %s -> %d %d %d %d\\n", p, g_mic_rt, g_mic_hold, g_mic_stopkey, g_mic_nofab); return 1; }',
     ' printf("ok  %-34s route=%d hold=%d stopkey=%d nofab=%d\\n", p, r, h, k, f); return 0; }',
     'int main(void) { int bad = 0;']
c += ['  bad += run("%s", %d, %d, %d, %d);' % x for x in cases]
c += ['  return bad != 0; }']
d = tempfile.mkdtemp()
open(os.path.join(d, 't.c'), 'w').write('\n'.join(c) + '\n')
subprocess.check_call(['gcc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-o', os.path.join(d, 't'), os.path.join(d, 't.c')])
rc = subprocess.call([os.path.join(d, 't')])
print('MIC CFG HOST TEST:', 'OK' if rc == 0 else 'FAILED'); sys.exit(rc)
