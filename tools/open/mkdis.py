#!/usr/bin/env python3
"""mkdis.py <elf> <out.dis>  - disassemble a section-stripped QNX SH4 ELF (car binary) with
symbol labels: dynsym symbols, PLT entries (plt.<name>), call targets resolved for
`mov.l L,rN; jsr @rN` (exe) and `mov.l L,rN; bsrf rN` (PIC), and GOT-offset loads
`mov.l @(r0,r12)` annotated with the GLOB_DAT/JMP_SLOT symbol. Analysis aid only."""
import sys, os, struct, subprocess, tempfile, re
sys.path.insert(0, os.path.expanduser('~/bmw-e61/toolchain/tools'))
from elfq import Elf
src, out = sys.argv[1], sys.argv[2]
e = Elf(src)
tv, to, ts = min(e.loads)
text = e.d[to:to + ts]
syms = {}
for s in e.syms:
    if s['name'] and s['shndx'] != 0 and tv <= s['value'] < tv + ts:
        syms.setdefault(s['value'], s['name'])
got = {r[0]: r[2] for r in e.relocs if r[1] in ('JMP_SLOT', 'GLOB_DAT') and r[2]}
gotbase = e.T.get(3, 0)
jslots = {r[0]: r[2] for r in e.relocs if r[1] == 'JMP_SLOT'}
pic = e.type == 3
# PLT entries: literal word == slot address (exe) or slot - GOT (pic), with jmp before it
for off in range(0, len(text) - 4, 2):
    w, = struct.unpack_from('<I', text, off)
    for a, n in jslots.items():
        if (not pic and w == a) or (pic and w == a - gotbase):
            seg = text[max(0, off - 12):off]
            if b'\x2b\x41' in seg or b'\x2b\x40' in seg:
                ent = tv + off - 8
                # PIC PLT: find start (mov.l L,r0)
                syms.setdefault(ent, 'plt.' + n)
with tempfile.TemporaryDirectory() as td:
    b = os.path.join(td, 't.bin'); open(b, 'wb').write(text)
    o = os.path.join(td, 't.o')
    args = ['sh4-linux-gnu-objcopy', '-I', 'binary', '-O', 'elf32-sh-linux', '-B', 'sh4',
            '--rename-section', '.data=.text,alloc,load,contents,code,readonly']
    for v, n in syms.items():
        args += ['--add-symbol', '%s=.text:%#x,function,global' % (n, v - tv)]
    subprocess.check_call(args + [b, o])
    d = subprocess.check_output(['sh4-linux-gnu-objdump', '-d', '-z', '-m', 'sh4', '--adjust-vma=%#x' % tv, o], text=True)
def nm(a):
    if a in syms: return syms[a]
    return None
lit = {}
outl = []
rx_lit = re.compile(r'^\s*([0-9a-f]+):\s.*mov\.[lw]\s+.*?,(r\d+)\s+! ([0-9a-f]+)')
rx_call = re.compile(r'^\s*([0-9a-f]+):\s.*\b(jsr|bsrf|jmp|braf)\s+@?(r\d+)')
rx_gotl = re.compile(r'mov\.l\s+@\(r0,r12\),')
lastr0 = None
for ln in d.splitlines():
    m = rx_lit.match(ln)
    if m:
        v = int(m.group(3), 16); lit[m.group(2)] = v
        if m.group(2) == 'r0': lastr0 = v
        if pic and (gotbase + v) in got: ln += '   [GOT %s]' % got[gotbase + v]
        elif nm(v): ln += '   [%s]' % nm(v)
        elif v in got: ln += '   [&GOT %s]' % got[v]
    m = rx_call.match(ln)
    if m and m.group(3) in lit:
        pc = int(m.group(1), 16); v = lit[m.group(3)]
        t = (pc + 4 + v) & 0xffffffff if m.group(2) in ('bsrf', 'braf') else v
        ln += '   -> %s' % (nm(t) or hex(t))
    if rx_gotl.search(ln) and lastr0 is not None and (gotbase + lastr0) in got:
        ln += '   [GOT %s]' % got[gotbase + lastr0]
    outl.append(ln)
open(out, 'w').write('\n'.join(outl) + '\n')
