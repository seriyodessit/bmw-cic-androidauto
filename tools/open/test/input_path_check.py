#!/usr/bin/env python3
"""v4.6.1 static check of the iDrive input path in src/libcicaa/aa_core.c:
- cicaa_input() stamps every event with its enqueue time (latency stats),
- read_msg() sends queued input before every USB wait in the live session and never waits
  longer than AA_IN_POLL_MS (<= 20 ms) there,
- input_drain() still sends the queue (main loop) and the IDR/projection block is unchanged
  in position (after the queue).
Usage: input_path_check.py src/libcicaa/aa_core.c"""
import re, sys
src = open(sys.argv[1], encoding="utf-8").read()
fails = []
def need(cond, msg):
    if not cond: fails.append(msg)
m = re.search(r"int cicaa_input\(int kind, int code, int value\)\n\{(.*?)\n\}", src, re.S)
need(m and "g_inq[i].t = mono_us()" in m.group(1), "cicaa_input does not stamp the enqueue time")
m = re.search(r"#define AA_IN_POLL_MS (\d+)", src)
need(m and 1 <= int(m.group(1)) <= 20, "AA_IN_POLL_MS missing or > 20 ms")
m = re.search(r"static int read_msg\(aa_t \*a, int timeout_ms\)\n\{(.*?)\n\}\n", src, re.S)
body = m.group(1) if m else ""
i_send = body.find("input_send_queued(a)"); i_cap = body.find("tmo = AA_IN_POLL_MS"); i_recv = body.find("a->t->recv(")
need(0 <= i_send < i_recv and 0 <= i_cap < i_recv, "read_msg: queued input not sent / wait not capped before recv")
need("if (a->enc)" in body, "read_msg: input only in the encrypted live session")
m = re.search(r"static void input_drain\(aa_t \*a\)\n\{(.*?)\n\}\n", src, re.S)
d = m.group(1) if m else ""
need(d.strip().startswith("input_send_queued(a);") and "av_native_want_idr()" in d, "input_drain: queue first, then IDR block")
m = re.search(r"static void input_send_queued\(aa_t \*a\)\n\{(.*?)\n\}\n", src, re.S)
need(m and "input_lat(a, kind, code, t_in, depth)" in m.group(1), "input_send_queued: no latency stats")
for f in fails: print("FAIL", f)
if fails: sys.exit(1)
print("input path check OK")
