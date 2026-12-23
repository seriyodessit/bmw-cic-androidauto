#!/usr/bin/env python3
"""v3: check the iDrive (CCS) / reverse-gear hook tables of AAPlugin.cpp against the car's
HmiMain. For every g_zh row: vtable symbol + 32 bytes (virtual slot 6) == expected handler.
For every kZGet row: the getter starts with the 12 bytes the plugin checks at run time and
really reads the field it is used for (this+off, 2 or 4 bytes):
  4 bytes: "add #124,r1 ; mov.l @(off-124,r1),r1"  (off 124: "add #64,r1 ; mov.l @(60,r1),r1")
  2 bytes: "mov.w <literal off>,r0 ; mov.w @(r0,r8),r1"
Also checks that the old rear-seat EC hooks (v2, never fired) are gone.
usage: check_zbe.py AAPlugin.cpp HmiMain toolchain/tools"""
import re, struct, sys
sys.path.insert(0, sys.argv[3])
from elfq import Elf
src = open(sys.argv[1]).read()
hooks = re.findall(r'\{"(_ZTV[^"]+)", "([^"]+)", (0x[0-9a-f]+)UL, 0, 0, &zbe_\w+\}', src)
gets = re.findall(r'\{(0x[0-9a-f]+)UL, (\d+), ([24])\}', src[src.index('kZGet[ZG_N]'):])
data = open(sys.argv[2], 'rb').read()
phoff = struct.unpack_from('<I', data, 28)[0]; phnum = struct.unpack_from('<H', data, 44)[0]
segs = []
for i in range(phnum):
    t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', data, phoff + 32 * i)
    if t == 1: segs.append((va, off, fs))
def rd(va, n=4):
    for v, o, fs in segs:
        if v <= va < v + fs: return data[o + va - v:o + va - v + n]
    raise SystemExit('address %x not in file' % va)
d = Elf(sys.argv[2]).defined()
sig = struct.pack('<3I', 0x2f962f86, 0x2fe62fc6, 0xc70e4f22)
bad = 0
for vt, tag, exp in hooks:
    s = d.get(vt)
    if s is None: print('%-18s %s MISSING in dynsym -> BAD' % (tag, vt)); bad += 1; continue
    a = s if isinstance(s, int) else s['value']
    slot = struct.unpack('<I', rd(a + 32))[0]
    ok = slot == int(exp, 16)
    print('%-18s vtable %08x slot6 %08x expect %s -> %s' % (tag, a, slot, exp, 'OK' if ok else 'BAD'))
    bad += not ok
def reads_field(g, off, size):
    code = rd(g, 0x50)
    hw = [struct.unpack_from('<H', code, i)[0] for i in range(0, len(code), 2)]
    if size == 4:
        if off == 124: pat = [0x7140, 0x511f]
        else:
            k = off - 124
            if k < 0 or k % 4 or k // 4 > 15: return False
            pat = [0x717c, 0x5110 | (k // 4)]
        return any(hw[i:i + 2] == pat for i in range(len(hw) - 1))
    for i, h in enumerate(hw):                      # mov.w @(disp,pc),r0
        if h & 0xff00 == 0x9000:
            lit = g + 2 * i + 4 + 2 * (h & 0xff)
            if struct.unpack('<H', rd(lit, 2))[0] == off and 0x018d in hw: return True
    return False
for g, off, size in gets:
    a = int(g, 16); off = int(off); size = int(size)
    s_ok = rd(a, 12) == sig; f_ok = reads_field(a, off, size)
    print('getter %08x this+%-3d %d bytes  sig %s field %s -> %s' % (a, off, size, s_ok, f_ok, 'OK' if s_ok and f_ok else 'BAD'))
    bad += not (s_ok and f_ok)
# v4.2: consume hooks - pinned handler code == HmiMain, and every decoder the plugin calls
# directly is exactly what the handler calls (bsrf targets), notify 0x088dd29c only in the handler
def calls(a0, a1):
    lit = {}; out = []
    for pc in range(a0, a1, 2):
        i = struct.unpack('<H', rd(pc, 2))[0]
        if i & 0xf000 == 0xd000: lit[(i >> 8) & 15] = struct.unpack('<I', rd(((pc + 4) & ~3) + 4 * (i & 0xff)))[0]
        elif i & 0xf0ff == 0x0003 and (i >> 8) & 15 in lit: out.append((pc + 4 + lit[(i >> 8) & 15]) & 0xffffffff)
    return out
for name, a, n, end, fn in (('kZbeRotCode', 0x0891992c, 92, 0x08919a40, 'zbe_rot_decode'), ('kZbePushCode', 0x08919ccc, 86, 0x08919dca, 'zbe_push_decode')):
    tab = [int(x, 16) for x in re.findall(r'0x([0-9a-f]{8})UL', src[src.index(name + '['):src.index('};', src.index(name + '['))])]
    c_ok = len(tab) == n and list(struct.unpack('<%dI' % n, rd(a, 4 * n))) == tab
    body = src[src.index('static int ' + fn):]; body = body[:body.index('\n}\n')]
    used = [int(x, 16) for x in re.findall(r'\(\(Z(?:Dec3|Dec4|Valid)\)(0x[0-9a-f]+)UL\)', body)]
    hc = calls(a, end)
    want = [t for t in hc if t not in (0x08a6c39c, 0x08a6d6e8, 0x088dd29c)]   # error paths / notify
    d_ok = used == want and hc.count(0x088dd29c) == 2
    print('%s %08x: code %s, decoder calls %s -> %s' % (name, a, c_ok, ' '.join('%08x' % t for t in used), 'OK' if c_ok and d_ok else 'BAD (handler %s)' % ' '.join('%08x' % t for t in want)))
    bad += not (c_ok and d_ok)
# upstream-1218: active-application reader (AAPlugin.cpp active_app): vptr = vtable symbol + 8, slot 6 =
# the getter (its first 8 bytes as checked at run time, it returns word 15), slot 5 stores word 15, the
# instance is a run-time constructed object (zero in the file) that the code reaches GOT-relative.
m = re.search(r'kAppMgr = (0x[0-9a-f]+)UL, kAppMgrVptr = (0x[0-9a-f]+)UL, kAppGetter = (0x[0-9a-f]+)UL', src)
am, avp, ag = (int(x, 16) for x in m.groups())
s = d.get('_ZTV22CHmiApplicationManager'); vt = s if isinstance(s, int) else (s or {}).get('value', 0)
w = lambda a: struct.unpack('<I', rd(a))[0]
ok_vt = vt + 8 == avp and w(avp + 24) == ag
ok_get = rd(ag, 8) == struct.pack('<2I', 0x4f222fe6, 0x504f6ef3)
setter = rd(w(avp + 20), 0x40)
ok_set = any((h & 0xf00f) == 0x100f for h in struct.unpack('<32H', setter))   # mov.l Rm,@(60,Rn)
got = Elf(sys.argv[2]).T[3]
ok_obj = rd(am, 64) == bytes(64) and struct.pack('<I', (am - got) & 0xffffffff) in data
print('appmgr %08x vptr %08x getter %08x: vtable %s getter %s setter@60 %s object(GOT-rel) %s -> %s' % (
    am, avp, ag, ok_vt, ok_get, ok_set, ok_obj, 'OK' if ok_vt and ok_get and ok_set and ok_obj else 'BAD'))
bad += not (ok_vt and ok_get and ok_set and ok_obj)
old = 'CPxyControlElementsEC' in re.sub(r'/\*.*?\*/', '', src, flags=re.S)
print('zbe hooks:', len(hooks), 'getters:', len(gets), 'old EC hooks left:', old)
sys.exit(1 if bad or len(hooks) != 3 or len(gets) != 7 or old else 0)
