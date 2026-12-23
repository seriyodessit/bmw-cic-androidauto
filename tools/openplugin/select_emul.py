#!/usr/bin/env python3
"""select_emul.py HmiMain : emulate AAPlugin's iba_profile_select() over ALL profiles of
src/plugin/iba_profiles.h (in table order, with SigFix and the per-profile skip list) on a
HmiMain file, using the anchors of iba_firmware.h + iba_marshal.h. Prints which profile
the plugin would pick and the first mismatch of every profile before it."""
import sys, re, struct, os
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'plugin')
d = open(sys.argv[1], 'rb').read()
ph, = struct.unpack_from('<I', d, 28); loads = []
for i in range(struct.unpack_from('<H', d, 44)[0]):
    p = struct.unpack_from('<8I', d, ph + 32 * i)
    if p[0] == 1: loads.append(p)
def mem(va, n):
    for p in loads:
        if p[2] <= va and va + n <= p[2] + p[4]: return d[va - p[2] + p[1]: va - p[2] + p[1] + n]
    return None
def hexbytes(s): return bytes(int(x, 16) for x in s.split(','))
src = open(os.path.join(R, 'iba_firmware.h')).read() + open(os.path.join(R, 'iba_marshal.h')).read()
anchors = [(int(a, 16), hexbytes(b)) for a, b in re.findall(r'\{0x([0-9a-f]+)UL,\{([^}]*)\}\}', src)]
prof = open(os.path.join(R, 'iba_profiles.h')).read()
def table(name, kind):
    if name in ('0', None): return {}
    m = re.search(r'static const %s %s\[\] = \{(.*?)\n\};' % (kind, name), prof, re.S)
    body = m.group(1)
    if kind == 'IbaXlat':
        return {int(a, 16): int(b, 16) for a, b in re.findall(r'\{0x([0-9a-f]+)UL, 0x([0-9a-f]+)UL\}', body)}
    if kind == 'IbaSigFix':
        return {int(a, 16): hexbytes(b) for a, b in re.findall(r'\{0x([0-9a-f]+)UL, \{([^}]*)\}\}', body)}
    return {int(a, 16) for a in re.findall(r'0x([0-9a-f]+)UL', body)}
rows = re.search(r'kIbaProfiles\[\] = \{(.*?)\n\};', prof, re.S).group(1)
print('anchors+marshal:', len(anchors))
for m in re.finditer(r'\{"([^"]+)",\s*(\w+),\s*[^,]+,\s*(\w+),\s*[^,]+\)?(?:,\s*(-?\w+),\s*(\w+),\s*(\w+),\s*(\w+),[^}]*)?\}', rows):
    name, xl, fx, delta, ex, slot, skip = m.groups()
    xl = table(xl, 'IbaXlat'); fx = table(fx, 'IbaSigFix'); sk = table(skip, 'unsigned long') if skip else set()
    bad = None
    for a, b in anchors:
        if a in sk: continue
        want = fx.get(a, b); got = mem(xl.get(a, a), 32)
        if got != want: bad = (a, xl.get(a, a)); break
    print('%-36s %s' % (name, 'MATCH -> selected' if not bad else 'no (first mismatch %#x -> %#x)' % bad),
          '' if not delta else '[off_delta %s exec %s lmgr slot %s, %d skipped]' % (delta, ex, slot, len(sk)))
    if not bad: break
