#!/usr/bin/env python3
"""passthrough_check.py live.inc cicaalive.c - v4.4A static check: cicaalive sends the phone's video
frames to the DSP exactly as libcicaa put them in the ring. v4.3 rewrote frame_num inside them
(flush_renumber) and generated its own slices (flush_make); both are gone. Checks:
 - no v4.3 repeat-frame symbol is left (flush_make, flush_renumber, flush_cfg, g_fl_)
 - the ring frame bytes (rbuf + rp + sizeof h) are used only as the argument of video_data()
 - video_data() and data() take const pointers (they cannot write into the frame)"""
import re, sys
live, main = (open(p).read() for p in sys.argv[1:3])
bad = []
for sym in ('flush_make', 'flush_renumber', 'flush_cfg', 'g_fl_'):
    if sym in live or sym in main:
        bad.append('v4.3 repeat-frame code left: ' + sym)
uses = [m.start() for m in re.finditer(r'rbuf \+ rp \+ sizeof h', live)]
for u in uses:
    line = live[live.rfind('\n', 0, u) + 1: live.find('\n', u)]
    if 'video_data(rbuf + rp + sizeof h, h.len)' not in line:
        bad.append('frame bytes used outside video_data: ' + line.strip())
if not uses:
    bad.append('frame send not found')
if not re.search(r'static int video_data\(const unsigned char \*s', main):
    bad.append('video_data not const')
if not re.search(r'static int data\(const unsigned char \*s', main):
    bad.append('data not const')
for b in bad:
    print('FAIL:', b)
print('PASSTHROUGH CHECK', 'OK' if not bad else 'BAD', '(%d frame send site(s))' % len(uses))
sys.exit(1 if bad else 0)
