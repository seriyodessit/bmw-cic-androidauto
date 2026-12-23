#!/usr/bin/env python3
"""hud-draw rc2: the plugin's HUD probe cannot run without hud.txt.
Checks in AAPlugin.cpp: hud_probe_start() is called exactly once (from iba_check, after all its checks),
its first statement returns unless hud_txt_on(); hud_txt_on() only open()s AAP_DIR/hud.txt read-only;
no other hud_* function is reachable except through hud_probe_start (callbacks are registered there);
the probe calls no CIC address except the two getInstance functions."""
import re, sys
END = '/* ======================= hud-send:'   # the sender after it has its own test (hud_send_host_test.py)
src = open(sys.argv[1]).read()
calls = [m.start() for m in re.finditer(r'\bhud_probe_start\(\);', src)]
assert len(calls) == 1, 'hud_probe_start called %d times' % len(calls)
chk = src.rfind('static int iba_check(', 0, calls[0])
assert chk > 0 and 'g_iba.checked(); alog("CHECK_OK")' in src[calls[0]:calls[0] + 200], 'not at the end of iba_check'
body = src[src.index('static void hud_probe_start() {'):]
body = body[:body.index('\n}\n')]
first = body.split('\n')[1].strip()
assert first == 'if (!hud_txt_on()) return;', 'first statement: ' + first
txt = src[src.index('static int hud_txt_on() {'):]
txt = txt[:txt.index('\n}\n')]
assert 'open(AAP_DIR "/hud.txt", 0)' in txt and 'write' not in txt, 'hud_txt_on must only read hud.txt'
for name in ('hud_pr_read', 'hud_pr_cb0', 'hud_pr_cb1'):
    uses = [m.start() for m in re.finditer(r'\b%s\b' % name, src)]
    blk = src[src.index('/* hud-draw rc2: READ-ONLY probe'):src.index(END)]
    assert all(src.index('/* hud-draw rc2: READ-ONLY probe') <= u < src.index(END) for u in uses), name + ' used outside the probe block'
blk = src[src.index('/* hud-draw rc2: READ-ONLY probe'):src.index(END)]
addrs = set(re.findall(r'0x0[89][0-9a-f]{6}UL', blk))
assert addrs <= {'0x0898a85cUL', '0x08a473f0UL', '0x0898ce34UL', '0x08a47548UL', '0x08a6cf90UL', '0x08d2d5fcUL', '0x08d3a138UL'}, addrs
called = re.findall(r'\(\(Factory\)([^)]*)\)', blk)
assert called == ['h->get'], called
print('HUD PLUGIN CHECK OK: probe only with hud.txt on/test, read-only, called once from iba_check')
